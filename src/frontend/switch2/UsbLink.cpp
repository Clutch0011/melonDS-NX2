/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#include "UsbLink.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Config.h"
#include "Log.h"
#include "Util.h"

namespace Switch2
{

namespace
{

constexpr u16 kVendorId = 0x057E;
constexpr u16 kProductId = 0x3001; // sphaira's USB install and most homebrew use 3000
constexpr u32 kMagic = 0x4C32584E; // "NX2L"
constexpr size_t kTransferSize = 1024 * 1024; // page-aligned buffers, one transfer each
constexpr u32 kMaxText = 64 * 1024;
constexpr u64 kPartTimeoutNs = 10'000'000'000ull; // the rest of a message once it began
constexpr u64 kStopWaitUS = 2'000'000; // Stop() lets an answer go out first
constexpr size_t kStackSize = 0x10000;
constexpr int kPriority = 0x2D; // just below the main thread

// Max packet sizes: full, high and super speed.
constexpr u16 kPacketFull = 0x40, kPacketHigh = 0x200, kPacketSuper = 0x400;

u32 ReadLE32(const u8* p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

void WriteLE32(u8* p, u32 v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

std::vector<std::string> SplitWords(const std::string& line)
{
    std::vector<std::string> words;
    size_t i = 0;
    while (i < line.size())
    {
        while (i < line.size() && line[i] == ' ')
            i++;
        if (i >= line.size())
            break;
        std::string word;
        if (line[i] == '"')
        {
            i++;
            while (i < line.size() && line[i] != '"')
                word += line[i++];
            i++; // the closing quote
        }
        else
            while (i < line.size() && line[i] != ' ')
                word += line[i++];
        words.push_back(word);
    }
    return words;
}

// A path from the PC: "sdmc:/..." as it is, "/..." on the SD card, the
// others in the data folder.
std::string CardPath(const std::string& p)
{
    if (!strncmp(p.c_str(), "sdmc:/", 6))
        return p;
    if (!p.empty() && p[0] == '/')
        return "sdmc:" + p;
    return DataPath(p);
}

std::string Hex(const u8* data, size_t size)
{
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < size; i++)
    {
        s += digits[data[i] >> 4];
        s += digits[data[i] & 15];
    }
    return s;
}

bool ParseInt(const std::string& s, int& out)
{
    if (s.empty())
        return false;
    char* end = nullptr;
    const long v = strtol(s.c_str(), &end, 10);
    if (*end)
        return false;
    out = (int)v;
    return true;
}

// DS keys by name, "A+Up", in melonDS's order (bit 0 = A ... bit 11 = Y).
bool ParseDSKeys(const std::string& text, u32& keys)
{
    static const char* const names[12] = {"A", "B", "Select", "Start", "Right", "Left", "Up", "Down", "R", "L", "X", "Y"};
    keys = 0;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t plus = text.find('+', start);
        if (plus == std::string::npos)
            plus = text.size();
        const std::string name = text.substr(start, plus - start);
        int bit = -1;
        for (int i = 0; i < 12; i++)
            if (!strcasecmp(name.c_str(), names[i]))
                bit = i;
        if (bit < 0)
            return false;
        keys |= 1u << bit;
        start = plus + 1;
    }
    return keys != 0;
}

bool IsInputCommand(const std::string& c)
{
    return c == "ds" || c == "hold" || c == "release" || c == "touch" || c == "pad" || c == "panel" || c == "wait";
}

#ifdef NX2_SWITCH1
// The Switch 1 (the trial build, build/switch1-trial): libnx's own calls work
// there. They give pointers into libnx's tables; the link keeps copies (the
// same service objects and events), and usbDsExit closes the originals. Its
// own serial number lets the PC tell the two consoles apart when both are
// plugged in (tools/switch2-link.sh, NX2LINK_DEVICE).
constexpr char kProductName[] = "melonDS NX2 link (Switch 1)";
constexpr char kSerialNumber[] = "NX1LINK1";
UsbDsInterface* Sw1Interface = nullptr;

Result RegisterInterface(UsbDsInterface* out)
{
    const Result rc = usbDsRegisterInterface(&Sw1Interface);
    if (R_SUCCEEDED(rc))
        *out = *Sw1Interface;
    return rc;
}

Result AppendConfiguration(UsbDsInterface*, UsbDeviceSpeed speed, const void* data, size_t size)
{
    return usbDsInterface_AppendConfigurationData(Sw1Interface, speed, data, size);
}

Result RegisterEndpoint(UsbDsInterface*, UsbDsEndpoint* out, u8 address)
{
    UsbDsEndpoint* ep = nullptr;
    const Result rc = usbDsInterface_RegisterEndpoint(Sw1Interface, &ep, address);
    if (R_SUCCEEDED(rc))
        *out = *ep;
    return rc;
}

void ReleaseEndpoint(UsbDsEndpoint* ep)
{
    if (!ep->initialized)
        return;
    usbDsEndpoint_Cancel(ep);
    ep->initialized = false;
}
#else
constexpr char kProductName[] = "melonDS NX2 link";
constexpr char kSerialNumber[] = "NX2LINK1";

// Switch 2's usb:ds: libounce's usbDsRegisterInterface fails there (the
// control events it asks for) and its AppendConfigurationData sends the
// command id of the Switch 1, so the interface and the endpoints are made
// with the service's own commands, as sphaira does (source/usb/usbds.cpp,
// NaGaa95/sphaira 1.1.5, GPLv3).
Result RegisterInterface(UsbDsInterface* out)
{
    Service* ds = usbDsGetServiceSession();
    Result rc = 0;
    for (u8 slot = 0; slot < 4; slot++)
    {
        *out = {};
        serviceAssumeDomain(ds);
        rc = serviceDispatchIn(ds, 1, slot, .out_num_objects = 1, .out_objects = &out->s);
        if (R_SUCCEEDED(rc))
        {
            out->initialized = true;
            out->interface_index = slot;
            return 0;
        }
    }
    return rc;
}

Result AppendConfiguration(UsbDsInterface* interface, UsbDeviceSpeed speed, const void* data, size_t size)
{
    const u32 in = speed;
    serviceAssumeDomain(&interface->s);
    return serviceDispatchIn(&interface->s, 6, in,
                             .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
                             .buffers = {{data, size}});
}

Result RegisterEndpoint(UsbDsInterface* interface, UsbDsEndpoint* out, u8 address)
{
    *out = {};
    serviceAssumeDomain(&interface->s);
    Result rc = serviceDispatchIn(&interface->s, 0, address, .out_num_objects = 1, .out_objects = &out->s);
    if (R_FAILED(rc))
        return rc;
    out->initialized = true;
    Handle event = INVALID_HANDLE;
    serviceAssumeDomain(&out->s);
    rc = serviceDispatch(&out->s, 2, .out_handle_attrs = {SfOutHandleAttr_HipcCopy}, .out_handles = &event);
    if (R_SUCCEEDED(rc))
        eventLoadRemote(&out->CompletionEvent, event, false);
    return rc;
}

void ReleaseEndpoint(UsbDsEndpoint* ep)
{
    if (!ep->initialized)
        return;
    usbDsEndpoint_Cancel(ep);
    eventClose(&ep->CompletionEvent);
    serviceAssumeDomain(&ep->s);
    serviceClose(&ep->s);
    ep->initialized = false;
}
#endif

}

struct UsbLink::Source
{
    u64 Size = 0;
    std::function<size_t(u8*, size_t)> Read; // fills up to n bytes, returns how many
};

const std::string& LinkRequest::Arg(size_t i) const
{
    static const std::string none;
    return i < Words.size() ? Words[i] : none;
}

UsbLink::UsbLink()
{
    mutexInit(&Lock);
    condvarInit(&Answered);
    ueventCreate(&Cancel, false);
}

UsbLink::~UsbLink()
{
    Stop();
}

Result UsbLink::InitUsb()
{
    Result rc = usbDsInitialize();
    if (R_FAILED(rc))
        return rc;
    UsbUp = true;

    u8 iManufacturer = 0, iProduct = 0, iSerial = 0;
    static const u16 langs[1] = {0x0409};
    if (R_FAILED(rc = usbDsAddUsbLanguageStringDescriptor(nullptr, langs, 1)) ||
        R_FAILED(rc = usbDsAddUsbStringDescriptor(&iManufacturer, "melonDS NX2")) ||
        R_FAILED(rc = usbDsAddUsbStringDescriptor(&iProduct, kProductName)) ||
        R_FAILED(rc = usbDsAddUsbStringDescriptor(&iSerial, kSerialNumber)))
        return rc;

    usb_device_descriptor device = {};
    device.bLength = USB_DT_DEVICE_SIZE;
    device.bDescriptorType = USB_DT_DEVICE;
    device.bcdUSB = 0x0110;
    device.bMaxPacketSize0 = 0x40;
    device.idVendor = kVendorId;
    device.idProduct = kProductId;
    device.bcdDevice = 0x0100;
    device.iManufacturer = iManufacturer;
    device.iProduct = iProduct;
    device.iSerialNumber = iSerial;
    device.bNumConfigurations = 1;
    if (R_FAILED(rc = usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed_Full, &device)))
        return rc;
    device.bcdUSB = 0x0200;
    if (R_FAILED(rc = usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed_High, &device)))
        return rc;
    device.bcdUSB = 0x0300;
    device.bMaxPacketSize0 = 0x09; // 2^9 = 512 at super speed
    if (R_FAILED(rc = usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed_Super, &device)))
        return rc;

    // The binary object store: USB 2.0 extension (LPM) and super speed
    // capabilities, as libnx's usbComms has it.
    static const u8 bos[0x16] = {
        0x05, USB_DT_BOS, 0x16, 0x00, 0x02,
        0x07, USB_DT_DEVICE_CAPABILITY, 0x02, 0x02, 0x00, 0x00, 0x00,
        0x0A, USB_DT_DEVICE_CAPABILITY, 0x03, 0x00, 0x0E, 0x00, 0x03, 0x00, 0x00, 0x00,
    };
    if (R_FAILED(rc = usbDsSetBinaryObjectStore(bos, sizeof(bos))))
        return rc;

    if (R_FAILED(rc = RegisterInterface(&Interface)))
        return rc;

    usb_interface_descriptor intf = {};
    intf.bLength = USB_DT_INTERFACE_SIZE;
    intf.bDescriptorType = USB_DT_INTERFACE;
    intf.bInterfaceNumber = Interface.interface_index;
    intf.bNumEndpoints = 2;
    intf.bInterfaceClass = USB_CLASS_VENDOR_SPEC;
    intf.bInterfaceSubClass = USB_CLASS_VENDOR_SPEC;
    intf.bInterfaceProtocol = USB_CLASS_VENDOR_SPEC;

    usb_endpoint_descriptor epIn = {};
    epIn.bLength = USB_DT_ENDPOINT_SIZE;
    epIn.bDescriptorType = USB_DT_ENDPOINT;
    epIn.bEndpointAddress = USB_ENDPOINT_IN + Interface.interface_index + 1;
    epIn.bmAttributes = USB_TRANSFER_TYPE_BULK;
    usb_endpoint_descriptor epOut = epIn;
    epOut.bEndpointAddress = USB_ENDPOINT_OUT + Interface.interface_index + 1;

    usb_ss_endpoint_companion_descriptor companion = {};
    companion.bLength = sizeof(companion);
    companion.bDescriptorType = USB_DT_SS_ENDPOINT_COMPANION;
    companion.bMaxBurst = 0x0F;

    const struct
    {
        UsbDeviceSpeed Speed;
        u16 Packet;
    } speeds[] = {{UsbDeviceSpeed_Full, kPacketFull}, {UsbDeviceSpeed_High, kPacketHigh}, {UsbDeviceSpeed_Super, kPacketSuper}};
    for (const auto& s : speeds)
    {
        epIn.wMaxPacketSize = epOut.wMaxPacketSize = s.Packet;
        const bool super = s.Speed == UsbDeviceSpeed_Super;
        if (R_FAILED(rc = AppendConfiguration(&Interface, s.Speed, &intf, USB_DT_INTERFACE_SIZE)) ||
            R_FAILED(rc = AppendConfiguration(&Interface, s.Speed, &epIn, USB_DT_ENDPOINT_SIZE)) ||
            (super && R_FAILED(rc = AppendConfiguration(&Interface, s.Speed, &companion, USB_DT_SS_ENDPOINT_COMPANION_SIZE))) ||
            R_FAILED(rc = AppendConfiguration(&Interface, s.Speed, &epOut, USB_DT_ENDPOINT_SIZE)) ||
            (super && R_FAILED(rc = AppendConfiguration(&Interface, s.Speed, &companion, USB_DT_SS_ENDPOINT_COMPANION_SIZE))))
            return rc;
    }

    if (R_FAILED(rc = RegisterEndpoint(&Interface, &EndpointIn, epIn.bEndpointAddress)) ||
        R_FAILED(rc = RegisterEndpoint(&Interface, &EndpointOut, epOut.bEndpointAddress)) ||
        R_FAILED(rc = usbDsInterface_EnableInterface(&Interface)) ||
        R_FAILED(rc = usbDsEnable()))
        return rc;
    return 0;
}

void UsbLink::ExitUsb()
{
    ReleaseEndpoint(&EndpointIn);
    ReleaseEndpoint(&EndpointOut);
#ifdef NX2_SWITCH1
    Interface.initialized = false; // a copy: usbDsExit closes libnx's own
    Sw1Interface = nullptr;
#else
    if (Interface.initialized)
    {
        serviceAssumeDomain(&Interface.s);
        serviceClose(&Interface.s);
        Interface.initialized = false;
    }
#endif
    // usbDsExit closes only what libounce itself registered.
    if (UsbUp)
        usbDsExit();
    UsbUp = false;
}

bool UsbLink::Start(const std::string& selfPath)
{
    if (Started)
        return true;
    SelfPath = selfPath;
    RxBuffer = static_cast<u8*>(aligned_alloc(0x1000, kTransferSize));
    TxBuffer = static_cast<u8*>(aligned_alloc(0x1000, kTransferSize));
    if (!RxBuffer || !TxBuffer)
    {
        LogPrint("usb link: no memory for the buffers\n");
        free(RxBuffer);
        free(TxBuffer);
        RxBuffer = TxBuffer = nullptr;
        return false;
    }
    const u64 t0 = TimeUS();
    const Result rc = InitUsb();
    if (R_FAILED(rc))
    {
        LogPrint("usb link: the USB device did not start (0x%x)\n", rc);
        ExitUsb();
        free(RxBuffer);
        free(TxBuffer);
        RxBuffer = TxBuffer = nullptr;
        return false;
    }
    Quit = false;
    ueventClear(&Cancel);
    const int core = NextWorkerCore();
    Result trc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_FAILED(trc) || R_FAILED(trc = threadStart(&Worker)))
    {
        LogPrint("usb link: cannot start the thread (0x%x)\n", trc);
        threadClose(&Worker);
        ExitUsb();
        free(RxBuffer);
        free(TxBuffer);
        RxBuffer = TxBuffer = nullptr;
        return false;
    }
    RegisterThread("usb link", Worker.handle, core);
    Started = true;
    // The PC drives the app: no sleep for want of a person at the buttons.
    appletSetAutoSleepDisabled(true);
    LogPrint("usb link: on (VID %04X PID %04X, serial %s, interface %u) in %.1f ms, NRO %s\n", kVendorId, kProductId,
             kSerialNumber, Interface.interface_index, (TimeUS() - t0) / 1000.0, SelfPath.c_str());
    return true;
}

void UsbLink::Stop()
{
    if (!Started)
        return;
    Quit = true;
    mutexLock(&Lock);
    condvarWakeAll(&Answered);
    mutexUnlock(&Lock);
    // The answer to quit / restart is on its way out.
    const u64 t0 = TimeUS();
    while (Sending && TimeUS() - t0 < kStopWaitUS)
        svcSleepThread(5'000'000);
    ueventSignal(&Cancel);
    threadWaitForExit(&Worker);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    ExitUsb();
    free(RxBuffer);
    free(TxBuffer);
    RxBuffer = TxBuffer = nullptr;
    appletSetAutoSleepDisabled(false);
    Started = false;
    LogPrint("usb link: off\n");
}

void UsbLink::ThreadEntry(void* arg)
{
    static_cast<UsbLink*>(arg)->Run();
}

bool UsbLink::WaitConfigured()
{
    Event* changed = usbDsGetStateChangeEvent();
    while (!Quit)
    {
        UsbState state = UsbState_Detached;
        if (R_SUCCEEDED(usbDsGetState(&state)) && state == UsbState_Configured)
            return true;
        s32 idx = -1;
        waitMulti(&idx, 1'000'000'000ull, waiterForEvent(changed), waiterForUEvent(&Cancel));
        eventClear(changed);
    }
    return false;
}

bool UsbLink::Transfer(bool in, void* buffer, u32 size, u32& transferred, u64 timeoutNs)
{
    transferred = 0;
    UsbDsEndpoint* ep = in ? &EndpointIn : &EndpointOut;
    Event* changed = usbDsGetStateChangeEvent();
    u32 urb = 0;
    Result rc = usbDsEndpoint_PostBufferAsync(ep, buffer, size, &urb);
    if (R_FAILED(rc))
    {
        LogPrint("usb link: %s transfer of %u bytes not started (0x%x)\n", in ? "IN" : "OUT", size, rc);
        return false;
    }
    auto cancel = [&]()
    {
        usbDsEndpoint_Cancel(ep);
        // The canceled transfer still completes: not to be taken for the next.
        waitSingle(waiterForEvent(&ep->CompletionEvent), 100'000'000ull);
        eventClear(&ep->CompletionEvent);
        return false;
    };
    const u64 deadline = timeoutNs == UINT64_MAX ? 0 : armGetSystemTick() + armNsToTicks(timeoutNs);
    for (;;)
    {
        u64 wait = UINT64_MAX;
        if (deadline)
        {
            const s64 left = (s64)(deadline - armGetSystemTick());
            if (left <= 0)
                return cancel();
            wait = armTicksToNs(left);
        }
        s32 idx = -1;
        rc = waitMulti(&idx, wait, waiterForEvent(&ep->CompletionEvent), waiterForEvent(changed), waiterForUEvent(&Cancel));
        if (R_FAILED(rc))
        {
            if (deadline)
                continue; // the deadline check above ends it
            return cancel();
        }
        if (idx == 0)
            break;
        if (idx == 1)
        {
            eventClear(changed);
            UsbState state = UsbState_Detached;
            if (R_SUCCEEDED(usbDsGetState(&state)) && state == UsbState_Configured)
                continue;
            return cancel();
        }
        return cancel(); // Stop()
    }
    eventClear(&ep->CompletionEvent);
    UsbDsReportData report = {};
    u32 requested = 0;
    rc = usbDsEndpoint_GetReportData(ep, &report);
    if (R_SUCCEEDED(rc))
        rc = usbDsParseReportData(&report, urb, &requested, &transferred);
    if (R_FAILED(rc))
    {
        LogPrint("usb link: %s transfer failed (0x%x)\n", in ? "IN" : "OUT", rc);
        return false;
    }
    return true;
}

// The next transfer of a message that is not complete. The PC cuts a message
// into full transfers from its start, so nothing more of it comes after a
// short one: the PC's program was cut off (killed), and the end of that
// transfer is the start of a new message. All of it goes; the PC asks again.
bool UsbLink::ReadMore()
{
    u32 got = 0;
    if (RxLen == kTransferSize && Transfer(false, RxBuffer, kTransferSize, got, kPartTimeoutNs))
    {
        RxPos = 0;
        RxLen = got;
        return true;
    }
    RxPos = RxLen;
    return false;
}

bool UsbLink::ReadBytes(void* dst, size_t size)
{
    u8* out = static_cast<u8*>(dst);
    while (size)
    {
        if (RxPos == RxLen && !ReadMore())
            return false;
        const size_t n = std::min<size_t>(size, RxLen - RxPos);
        memcpy(out, RxBuffer + RxPos, n);
        RxPos += n;
        out += n;
        size -= n;
    }
    return true;
}

bool UsbLink::ReadMessage(u32& seq, std::string& line, u64& dataSize)
{
    // A message begins a transfer of its own.
    u32 got = 0;
    RxPos = RxLen = 0;
    if (!Transfer(false, RxBuffer, kTransferSize, got, UINT64_MAX))
        return false;
    RxLen = got;
    u8 header[16];
    if (got == 0 || !ReadBytes(header, sizeof(header)))
        return false;
    if (ReadLE32(header) != kMagic)
    {
        // Out of step (an earlier message cut off): this transfer goes.
        LogPrint("usb link: a message without the magic number, dropped\n");
        return false;
    }
    seq = ReadLE32(header + 4);
    const u32 textLen = ReadLE32(header + 8);
    dataSize = ReadLE32(header + 12);
    if (textLen > kMaxText)
    {
        LogPrint("usb link: a command of %u bytes, dropped\n", textLen);
        return false;
    }
    line.resize(textLen);
    return ReadBytes(line.data(), textLen);
}

bool UsbLink::ReadData(u64 size, const std::function<void(const u8*, size_t)>& sink)
{
    while (size)
    {
        if (RxPos == RxLen && !ReadMore())
            return false;
        const size_t n = std::min<u64>(size, RxLen - RxPos);
        if (sink)
            sink(RxBuffer + RxPos, n);
        RxPos += n;
        size -= n;
    }
    return true;
}

// The padding, and nothing after it: more would be a new message that
// filled up one that was cut off just before its end.
bool UsbLink::EndMessage(u64 total)
{
    u8 pad;
    return (total % 64 || ReadBytes(&pad, 1)) && RxPos == RxLen;
}

bool UsbLink::SendMessage(u32 seq, const std::string& text, Source& data)
{
    const u64 total = 16 + text.size() + data.Size;
    const bool pad = total % 64 == 0;
    size_t fill = 0;
    auto flush = [&]()
    {
        u32 sent = 0;
        const bool ok = Transfer(true, TxBuffer, fill, sent, kPartTimeoutNs) && sent == fill;
        fill = 0;
        return ok;
    };
    auto put = [&](const u8* p, size_t n)
    {
        while (n)
        {
            const size_t k = std::min(n, kTransferSize - fill);
            memcpy(TxBuffer + fill, p, k);
            fill += k;
            p += k;
            n -= k;
            if (fill == kTransferSize && !flush())
                return false;
        }
        return true;
    };

    u8 header[16];
    WriteLE32(header, kMagic);
    WriteLE32(header + 4, seq);
    WriteLE32(header + 8, text.size());
    WriteLE32(header + 12, data.Size);
    if (!put(header, sizeof(header)) || !put(reinterpret_cast<const u8*>(text.data()), text.size()))
        return false;
    u64 left = data.Size;
    while (left)
    {
        if (fill == kTransferSize && !flush())
            return false;
        const size_t want = std::min<u64>(left, kTransferSize - fill);
        const size_t got = data.Read ? data.Read(TxBuffer + fill, want) : 0;
        if (got == 0)
        {
            // A file that shrank: zeros, so that the PC still gets the size it was told.
            memset(TxBuffer + fill, 0, want);
            fill += want;
            left -= want;
            continue;
        }
        fill += got;
        left -= got;
        if (fill == kTransferSize && !flush())
            return false;
    }
    if (pad)
    {
        const u8 zero = 0;
        if (!put(&zero, 1))
            return false;
    }
    return fill == 0 || flush();
}

void UsbLink::Run()
{
    // The running NRO's hash, for the PC to tell which build answers.
    if (FILE* f = fopen(SelfPath.c_str(), "rb"))
    {
        Sha256Context ctx;
        sha256ContextCreate(&ctx);
        size_t n;
        while ((n = fread(TxBuffer, 1, kTransferSize, f)) > 0)
            sha256ContextUpdate(&ctx, TxBuffer, n);
        fclose(f);
        u8 hash[32];
        sha256ContextGetHash(&ctx, hash);
        SelfHash = Hex(hash, 6);
    }
    else
        SelfHash = "unknown";

    bool connected = false;
    while (!Quit)
    {
        if (!WaitConfigured())
            break;
        if (!connected)
        {
            UsbDeviceSpeed speed = UsbDeviceSpeed_None;
            usbDsGetSpeed(&speed);
            LogPrint("usb link: connected (speed %d: 2 full, 3 high, 4 super)\n", (int)speed);
            connected = true;
            RxPos = RxLen = 0;
        }
        u32 seq = 0;
        std::string line;
        u64 dataSize = 0;
        if (!ReadMessage(seq, line, dataSize))
        {
            UsbState state = UsbState_Detached;
            if (!Quit && (R_FAILED(usbDsGetState(&state)) || state != UsbState_Configured))
            {
                LogPrint("usb link: disconnected\n");
                connected = false;
            }
            continue;
        }
        Sending = true;
        Handle(seq, line, dataSize);
        Sending = false;
    }
}

void UsbLink::Handle(u32 seq, const std::string& line, u64 dataSize)
{
    LinkRequest req;
    req.Seq = seq;
    req.Line = line;
    req.Words = SplitWords(line);
    const std::string& cmd = req.Arg(0);
    std::string text;
    std::vector<u8> data;
    Source source;
    FILE* sourceFile = nullptr;
    size_t dataPos = 0;
    auto sendBuffer = [&]()
    {
        source.Size = data.size();
        dataPos = 0;
        source.Read = [&](u8* dst, size_t n)
        {
            n = std::min(n, data.size() - dataPos);
            memcpy(dst, data.data() + dataPos, n);
            dataPos += n;
            return n;
        };
    };
    auto fail = [&](const std::string& why) { text = "error " + why; };

    if (cmd == "put" || cmd == "update")
    {
        // The data goes straight to a file next to the target, which then
        // takes the target's place.
        const std::string target = cmd == "put" ? CardPath(req.Arg(1)) : SelfPath;
        const std::string part = target + ".part";
        FILE* f = (cmd == "update" || !req.Arg(1).empty()) ? fopen(part.c_str(), "wb") : nullptr;
        Sha256Context ctx;
        sha256ContextCreate(&ctx);
        u8 head[0x20] = {};
        u64 pos = 0;
        bool written = true; // a failed write still reads the rest
        const bool complete = ReadData(dataSize, [&](const u8* p, size_t n)
        {
            for (size_t i = 0; i < n && pos + i < sizeof(head); i++)
                head[pos + i] = p[i];
            pos += n;
            sha256ContextUpdate(&ctx, p, n);
            written = written && f && fwrite(p, 1, n, f) == n;
        }) && EndMessage(16 + line.size() + dataSize);
        const bool closed = f && fclose(f) == 0;
        if (!complete)
        {
            // The cable went or the PC's program was cut off: no answer, no half file.
            LogPrint("usb link: %s broke off after %llu of %llu bytes\n", cmd.c_str(), (unsigned long long)pos, (unsigned long long)dataSize);
            if (f)
                unlink(part.c_str());
            return;
        }
        u8 hash[32];
        sha256ContextGetHash(&ctx, hash);
        if (!f)
            fail(req.Arg(1).empty() ? "no path" : "cannot write " + part);
        else if (!written || !closed)
        {
            unlink(part.c_str());
            fail("cannot write " + part);
        }
        else if (cmd == "update" && (dataSize < 0x20 || memcmp(head + 0x10, "NRO0", 4)))
        {
            unlink(part.c_str());
            fail("not an NRO");
        }
        else
        {
            // update keeps the running NRO as .old; put replaces the target.
            const std::string old = target + ".old";
            bool ok;
            if (cmd == "update")
            {
                unlink(old.c_str());
                ok = rename(target.c_str(), old.c_str()) == 0 || !FileExists(target);
            }
            else
                ok = unlink(target.c_str()) == 0 || !FileExists(target);
            ok = ok && rename(part.c_str(), target.c_str()) == 0;
            if (!ok && cmd == "update" && !FileExists(target))
                rename(old.c_str(), target.c_str()); // back as it was
            if (ok)
            {
                text = "ok " + std::to_string(dataSize) + " sha256 " + Hex(hash, 32);
                LogPrint("usb link: %s %s, %llu bytes\n", cmd.c_str(), target.c_str(), (unsigned long long)dataSize);
            }
            else
            {
                unlink(part.c_str());
                fail("cannot put the file in place of " + target);
            }
        }
    }
    else
    {
        // No other command takes data.
        if (!ReadData(dataSize, {}) || !EndMessage(16 + line.size() + dataSize))
            return;

        if (cmd == "ping")
            text = std::string("ok melonDS NX2 ") + MELONDS_NX2_VERSION + " nro " + SelfHash + " path " + SelfPath;
        else if (cmd == "get")
        {
            const std::string path = CardPath(req.Arg(1));
            std::string log;
            // The log of this run is open for writing: only Log can read it.
            if (path == DataPath("melonDS.log") && LogReadBack(log))
            {
                text = "ok " + std::to_string(log.size());
                data.assign(log.begin(), log.end());
                sendBuffer();
            }
            else
            {
                struct stat st;
                sourceFile = req.Arg(1).empty() ? nullptr : fopen(path.c_str(), "rb");
                if (!sourceFile || fstat(fileno(sourceFile), &st) != 0)
                    fail("cannot read " + path);
                else
                {
                    text = "ok " + std::to_string((u64)st.st_size);
                    source.Size = st.st_size;
                    source.Read = [&](u8* dst, size_t n) { return fread(dst, 1, n, sourceFile); };
                }
            }
        }
        else if (cmd == "ls")
        {
            const std::string path = CardPath(req.Arg(1).empty() ? "." : req.Arg(1));
            DIR* dir = opendir(path.c_str());
            if (!dir)
                fail("cannot open " + path);
            else
            {
                std::string list;
                int count = 0;
                while (dirent* e = readdir(dir))
                {
                    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                        continue;
                    const std::string full = path + "/" + e->d_name;
                    struct stat st = {};
                    const bool isDir = stat(full.c_str(), &st) == 0 ? S_ISDIR(st.st_mode) : e->d_type == DT_DIR;
                    list += isDir ? "d " : "f " + std::to_string((u64)st.st_size) + " ";
                    list += e->d_name;
                    list += '\n';
                    count++;
                }
                closedir(dir);
                text = "ok " + std::to_string(count);
                data.assign(list.begin(), list.end());
                sendBuffer();
            }
        }
        else if (cmd == "rm")
        {
            const std::string path = CardPath(req.Arg(1));
            if (req.Arg(1).empty() || (unlink(path.c_str()) != 0 && rmdir(path.c_str()) != 0))
                fail("cannot remove " + path);
            else
                text = "ok";
        }
        else if (cmd == "mkdir")
        {
            const std::string path = CardPath(req.Arg(1));
            text = !req.Arg(1).empty() && MakeDirs(path) ? "ok" : "error cannot make " + path;
        }
        else if (cmd.empty())
            fail("no command");
        else
        {
            HandleOnMain(req, text, data);
            sendBuffer();
        }
    }

    if (text.empty())
        text = "error no answer";
    if (!sourceFile && !source.Read)
        sendBuffer();
    if (!SendMessage(seq, text, source))
        LogPrint("usb link: the answer to \"%s\" did not go out\n", cmd.c_str());
    if (sourceFile)
        fclose(sourceFile);
}

void UsbLink::HandleOnMain(const LinkRequest& req, std::string& text, std::vector<u8>& data)
{
    mutexLock(&Lock);
    Pending = req;
    HavePending = true;
    PendingTaken = false;
    PendingDone = false;
    while (!PendingDone && !Quit)
        condvarWaitTimeout(&Answered, &Lock, 100'000'000ull);
    if (PendingDone)
    {
        text = std::move(PendingText);
        data = std::move(PendingData);
    }
    else
        text = "error the app is closing";
    HavePending = false;
    PendingTaken = false;
    PendingDone = false;
    mutexUnlock(&Lock);
}

bool UsbLink::TakeRequest(LinkRequest& out)
{
    mutexLock(&Lock);
    const bool take = HavePending && !PendingTaken && !IsInputCommand(Pending.Arg(0));
    if (take)
    {
        PendingTaken = true;
        out = Pending;
    }
    mutexUnlock(&Lock);
    return take;
}

void UsbLink::Reply(const LinkRequest& req, const std::string& text, std::vector<u8> data)
{
    mutexLock(&Lock);
    if (HavePending && PendingTaken && !PendingDone && Pending.Seq == req.Seq)
    {
        PendingText = text;
        PendingData = std::move(data);
        PendingDone = true;
        condvarWakeAll(&Answered);
    }
    mutexUnlock(&Lock);
}

bool UsbLink::PanelTouch(int& x, int& y) const
{
    if (!PanelTouching)
        return false;
    x = PanelX;
    y = PanelY;
    return true;
}

void UsbLink::ApplyDS(u32& keys, bool& touching, int& x, int& y) const
{
    keys &= ~(DSHeld | DSPressed);
    if (DSTouch)
    {
        touching = true;
        x = DSTouchX;
        y = DSTouchY;
    }
}

bool UsbLink::InputCommand(const LinkRequest& req, std::string& text)
{
    const std::string& cmd = req.Arg(0);
    int frames = 0;
    auto framesArg = [&](size_t i, int def)
    {
        if (req.Arg(i).empty())
        {
            frames = def;
            return true;
        }
        return ParseInt(req.Arg(i), frames) && frames > 0 && frames <= 60 * 60 * 10;
    };
    auto start = [&](Timed kind)
    {
        TimedKind = kind;
        TimedLeft = frames;
        TimedReleased = false;
        TimedRequest = req;
        return false; // answered later, by Frame()
    };

    if (cmd == "hold" || cmd == "release")
    {
        u32 keys = 0;
        if (cmd == "release" && (req.Arg(1).empty() || !strcasecmp(req.Arg(1).c_str(), "all")))
            DSHeld = 0;
        else if (!ParseDSKeys(req.Arg(1), keys))
        {
            text = "error DS keys like A+Up (A B X Y L R Start Select Up Down Left Right)";
            return true;
        }
        else if (cmd == "hold")
            DSHeld = DSHeld | keys;
        else
            DSHeld = DSHeld & ~keys;
        text = "ok held " + std::to_string(DSHeld.load());
        return true;
    }
    if (cmd == "ds")
    {
        u32 keys = 0;
        if (!ParseDSKeys(req.Arg(1), keys) || !framesArg(2, 6))
        {
            text = "error usage: ds KEYS [FRAMES], keys like A+Up";
            return true;
        }
        DSPressed = keys;
        return start(Timed::DS);
    }
    if (cmd == "touch" || cmd == "panel")
    {
        int x = 0, y = 0;
        const bool panel = cmd == "panel";
        const int w = panel ? 1280 : 256, h = panel ? 720 : 192;
        if (!ParseInt(req.Arg(1), x) || !ParseInt(req.Arg(2), y) || x < 0 || y < 0 || x >= w || y >= h || !framesArg(3, 6))
        {
            text = panel ? "error usage: panel X Y [FRAMES], 0-1279 0-719 on the Switch's screen"
                         : "error usage: touch X Y [FRAMES], 0-255 0-191 on the DS's bottom screen";
            return true;
        }
        if (panel)
        {
            PanelX = x;
            PanelY = y;
            PanelTouching = true;
            return start(Timed::Panel);
        }
        DSTouchX = x;
        DSTouchY = y;
        DSTouch = true;
        return start(Timed::Touch);
    }
    if (cmd == "pad")
    {
        u64 buttons = 0;
        if (!ButtonsFromText(req.Arg(1), buttons) || !buttons || !framesArg(2, 4))
        {
            text = "error usage: pad BUTTONS [FRAMES], buttons like ZL+A (A B X Y L R ZL ZR Plus Minus Up Down Left Right LStick RStick)";
            return true;
        }
        PadHeld = buttons;
        return start(Timed::Pad);
    }
    if (cmd == "wait")
    {
        if (!framesArg(1, 1))
        {
            text = "error usage: wait FRAMES";
            return true;
        }
        return start(Timed::Wait);
    }
    text = "error unknown input command";
    return true;
}

void UsbLink::Frame()
{
    if (!Started)
        return;
    Turns++;

    // The press in progress: held for its frames, then one frame released,
    // then answered (two presses in a row are two presses).
    if (TimedKind != Timed::None)
    {
        bool done = false;
        if (TimedReleased)
            done = true;
        else if (--TimedLeft <= 0)
        {
            switch (TimedKind)
            {
            case Timed::DS: DSPressed = 0; break;
            case Timed::Touch: DSTouch = false; break;
            case Timed::Pad: PadHeld = 0; break;
            case Timed::Panel: PanelTouching = false; break;
            default: break;
            }
            TimedReleased = true;
            done = TimedKind == Timed::Wait;
        }
        if (!done)
            return;
        TimedKind = Timed::None;
        mutexLock(&Lock);
        if (HavePending && PendingTaken && !PendingDone && Pending.Seq == TimedRequest.Seq)
        {
            PendingText = "ok frame " + std::to_string(Turns);
            PendingData.clear();
            PendingDone = true;
            condvarWakeAll(&Answered);
        }
        mutexUnlock(&Lock);
    }

    LinkRequest req;
    mutexLock(&Lock);
    const bool take = HavePending && !PendingTaken && IsInputCommand(Pending.Arg(0));
    if (take)
    {
        PendingTaken = true;
        req = Pending;
    }
    mutexUnlock(&Lock);
    if (!take)
        return;
    std::string text;
    if (InputCommand(req, text))
        Reply(req, text);
}

void UsbLink::RequestExit(bool restart, const std::string& args)
{
    ExitRestart = restart;
    ExitArgs = args;
    ExitWanted = true;
}

void UsbLink::FinishExit()
{
    if (!ExitWanted || !ExitRestart)
        return;
    if (!envHasNextLoad())
    {
        LogPrint("usb link: cannot start again: the loader does not take a next program\n");
        return;
    }
    std::string argv = "\"" + SelfPath + "\"";
    if (!ExitArgs.empty())
        argv += " " + ExitArgs;
    const Result rc = envSetNextLoad(SelfPath.c_str(), argv.c_str());
    LogPrint("usb link: next start %s (0x%x)\n", argv.c_str(), rc);
}

}

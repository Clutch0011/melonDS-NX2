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

#include "Emulator.h"

#include <algorithm>
#include <chrono>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vector>

#include <switch.h>

#include "ARCodeFile.h"
#include "ARDatabaseDAT.h"
#include "CRC32.h"
#include "Args.h"
#include "DSi.h"
#include "DSi_NAND.h"
#include "FreeBIOS.h"
#include "GPU_Soft.h"
#ifdef OGLRENDERER_ENABLED
#include "GPU_OpenGL.h"
#endif
#include "NDS.h"
#include "NDSCart.h"
#include "RTC.h"
#include "SPI_Firmware.h"
#include "Savestate.h"
#include "frontend/mic_blow.h"

#ifdef JIT_ENABLED
#include "ARMJIT_Global.h"
#endif

#include "Achievements.h"
#include "Archive.h"
#include "Config.h"
#include "Lang.h"
#include "Log.h"
#include "RomHash.h"
#include "SafeFile.h"
#include "UsbPlay.h"
#include "SaveManager.h"
#include "SaveStates.h"
#include "Util.h"

using namespace melonDS;
using melonDS::Platform::Log;
using melonDS::Platform::LogLevel;

namespace Switch2
{

// The core's software renderer, timing its scanline drawing on the emulation
// thread for the frame statistics. DrawScanline also waits for the 3D render
// thread (SoftRenderer3D::GetLine); those waits are taken out, since they
// are counted as waits for the 3D thread.
class TimedSoftRenderer : public SoftRenderer
{
public:
    explicit TimedSoftRenderer(melonDS::NDS& nds) : SoftRenderer(nds) {}

    void DrawScanline(u32 line) override
    {
        const u64 waitBefore = MainThreadWaitTicks();
        const u64 start = armGetSystemTick();
        SoftRenderer::DrawScanline(line);
        DrawTicks += armGetSystemTick() - start;
        WaitTicks += MainThreadWaitTicks() - waitBefore;
    }

    void DrawSprites(u32 line) override
    {
        const u64 start = armGetSystemTick();
        SoftRenderer::DrawSprites(line);
        DrawTicks += armGetSystemTick() - start;
    }

    u64 TakeDrawTicks()
    {
        const u64 ticks = DrawTicks > WaitTicks ? DrawTicks - WaitTicks : 0;
        DrawTicks = WaitTicks = 0;
        return ticks;
    }

private:
    u64 DrawTicks = 0;
    u64 WaitTicks = 0;
};

#ifdef OGLRENDERER_ENABLED
// The core's OpenGL renderer (the classic one; the compute shader 3D
// renderer is left out), timing its work on the emulation thread for the
// frame statistics (RendererStats).
//
// Early flush (not in upstream): glFlush after the final pass (VBlank, line
// 192) and after the 3D start (line 215). Zink submits a frame's GL work only
// at a flush, which otherwise is the swap: with the one-frame queue the GPU
// then starts only after the whole frame is emulated, and emulation + GPU
// work must fit one refresh. Flushing early lets the GPU draw while the rest
// of the frame (the game's VBlank work) is emulated: 54 -> 60 fps in Log 30,
// 7 us per flush on this thread. See SWITCH2-UPSTREAM.md.
class TimedGLRenderer : public GLRenderer
{
public:
    explicit TimedGLRenderer(melonDS::NDS& nds) : GLRenderer(nds, false) {}

    void DrawScanline(u32 line) override
    {
        const u64 start = armGetSystemTick();
        GLRenderer::DrawScanline(line);
        Add(Stats.Ticks2D, start);
    }

    void DrawSprites(u32 line) override
    {
        const u64 start = armGetSystemTick();
        GLRenderer::DrawSprites(line);
        Add(Stats.Ticks2D, start);
    }

    void VBlank() override
    {
        const u64 start = armGetSystemTick();
        GLRenderer::VBlank();
        Add(Stats.TicksScreen, start);
        Stats.Frames++;
        ScreenDoneTick = Flush();
    }

    void Start3DRendering() override
    {
        const u64 start = armGetSystemTick();
        GLRenderer::Start3DRendering();
        Add(Stats.Ticks3D, start);
        Start3DDoneTick = Flush();
    }

    void Finish3DRendering() override
    {
        const u64 start = armGetSystemTick();
        GLRenderer::Finish3DRendering();
        Add(Stats.Ticks3D, start);
    }

    void Restart3DRendering() override
    {
        const u64 start = armGetSystemTick();
        GLRenderer::Restart3DRendering();
        Add(Stats.Ticks3D, start);
    }

    void SyncVRAMCapture(u32 bank, u32 start, u32 len, bool complete) override
    {
        const u64 t0 = armGetSystemTick();
        GLRenderer::SyncVRAMCapture(bank, start, len, complete);
        AddCapture(t0);
        Stats.CaptureSyncs++;
    }

    bool StartCaptureRead(u32 bank, u32 start, u32 len) override
    {
        const u64 t0 = armGetSystemTick();
        const bool started = GLRenderer::StartCaptureRead(bank, start, len);
        Stats.TicksCaptureStart += AddCapture(t0);
        return started;
    }

    void FinishCaptureRead(u32 bank, u32 start, u32 len) override
    {
        const u64 t0 = armGetSystemTick();
        GLRenderer::FinishCaptureRead(bank, start, len);
        Stats.TicksCaptureFinish += AddCapture(t0);
        Stats.CaptureSyncs++;
        Stats.CapturesAhead++;
    }

    // Right after RunFrame: also counts the time left after the final pass
    // and the 3D start (with fast-forward, of the last frame only).
    u64 TakeFrameTicks()
    {
        const u64 now = armGetSystemTick();
        if (ScreenDoneTick)
        {
            Stats.LeadFrames++;
            Stats.LeadScreenTicks += now - ScreenDoneTick;
            if (Start3DDoneTick > ScreenDoneTick)
                Stats.Lead3DTicks += now - Start3DDoneTick;
        }
        ScreenDoneTick = Start3DDoneTick = 0;

        const u64 ticks = FrameTicks;
        FrameTicks = 0;
        return ticks;
    }

    RendererStats TakeStats()
    {
        RendererStats s = Stats;
        s.GL = true;
        Stats = RendererStats();
        return s;
    }

private:
    // The early flush: hands the queued work to the GPU. With Mesa's GL
    // thread, glFlush only queues the flush for it (7 us here, Log 30).
    // Returns the tick after it.
    u64 Flush()
    {
        const u64 start = armGetSystemTick();
        glFlush();
        Add(Stats.TicksFlush, start);
        Stats.Flushes++;
        return armGetSystemTick();
    }

    u64 AddCapture(u64 start)
    {
        const u64 ticks = armGetSystemTick() - start;
        Stats.TicksCapture += ticks;
        Stats.CaptureMaxTicks = std::max(Stats.CaptureMaxTicks, ticks);
        FrameTicks += ticks;
        return ticks;
    }

    void Add(u64& to, u64 start)
    {
        const u64 ticks = armGetSystemTick() - start;
        to += ticks;
        FrameTicks += ticks;
    }

    RendererStats Stats;
    u64 FrameTicks = 0;      // all of it, since TakeFrameTicks
    u64 ScreenDoneTick = 0;  // after this frame's final pass (and its flush), 0 before
    u64 Start3DDoneTick = 0; // after this frame's 3D start (and its flush), 0 before
};
#else
class TimedGLRenderer {};
#endif

const char* RendererKindName(RendererKind kind)
{
    switch (kind)
    {
    case RendererKind::OpenGL: return "OpenGL";
    default: return "software";
    }
}

// Larger files are not DS ROMs (the biggest retail cartridge is 512 MiB).
constexpr long kMaxROMSize = 512 * 1024 * 1024;

// What came of reading a file. A save that is there but cannot be read must
// not pass for none: the game would start without it and write over it.
enum class FileRead { OK, Missing, Empty, TooLarge, Failed };

// data and length only change when all of the file was read.
static FileRead ReadFile(const std::string& path, std::unique_ptr<u8[]>& data, u32& length,
                         long maxSize = kMaxROMSize)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return NoSuchFile(path, errno) ? FileRead::Missing : FileRead::Failed;

    const bool atEnd = fseek(f, 0, SEEK_END) == 0;
    const long size = atEnd ? ftell(f) : -1;
    if (size <= 0 || size > maxSize || fseek(f, 0, SEEK_SET) != 0)
    {
        fclose(f);
        return size == 0 ? FileRead::Empty : size > maxSize ? FileRead::TooLarge : FileRead::Failed;
    }

    auto contents = std::make_unique<u8[]>(size);
    const bool ok = fread(contents.get(), size, 1, f) == 1;
    fclose(f);
    if (!ok)
        return FileRead::Failed;

    data = std::move(contents);
    length = (u32)size;
    return FileRead::OK;
}

static bool ReadWholeFile(const std::string& path, std::unique_ptr<u8[]>& data, u32& length,
                          long maxSize = kMaxROMSize)
{
    return ReadFile(path, data, length, maxSize) == FileRead::OK;
}

// BIOS, firmware and NAND files in the data directory. The DSi files go by
// the names a dump with dumpTool gives them, then by the names this port
// used before (BiosStatus).
static const char* kBios9 = "bios9.bin";
static const char* kBios7 = "bios7.bin";
static const char* kFirmware = "firmware.bin";
// The built-in firmware's Wi-Fi settings (access points, WFC ID), as the Qt
// frontend keeps them.
static const char* kWifiSettings = "wfcsettings.bin";
static const char* const kDSiBios9Names[] = {"bios9i.bin", "dsibios9.bin"};
static const char* const kDSiBios7Names[] = {"bios7i.bin", "dsibios7.bin"};
static const char* const kDSiFirmwareNames[] = {"dsfirmware.bin", "dsifirmware.bin"};
static const char* const kDSiNandNames[] = {"nand.bin", "dsinand.bin"};

static long FileSizeOf(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fclose(f);
    return size;
}

static bool IsFirmwareSize(long size)
{
    return size == 0x20000 || size == 0x40000 || size == 0x80000;
}

static bool IsDSiBiosSize(long size) { return size == (long)DSiBIOSSize; }
static bool IsDSiFirmwareSize(long size) { return size == 0x20000; }
static bool IsNandSize(long size) { return size > 0; }

// The first of the names whose file has a size that fits; null if none.
template <size_t N>
static const char* FindDataFile(const char* const (&names)[N], bool (*sizeFits)(long))
{
    for (const char* name : names)
        if (sizeFits(FileSizeOf(DataPath(name))))
            return name;
    return nullptr;
}

void Emulator::RecoverFirmwareFiles()
{
    RecoverFile(DataPath(kFirmware));
    RecoverFile(DataPath(kWifiSettings));
    for (const char* name : kDSiFirmwareNames)
        RecoverFile(DataPath(name));
}

BiosStatus Emulator::CheckBios()
{
    BiosStatus st;
    st.DSBios = FileSizeOf(DataPath(kBios9)) == (long)ARM9BIOSSize &&
                FileSizeOf(DataPath(kBios7)) == (long)ARM7BIOSSize;

    const long fw = FileSizeOf(DataPath(kFirmware));
    if (IsFirmwareSize(fw))
    {
        st.FirmwareSize = (u32)fw;
        // The console type is byte 0x1D of the header.
        if (FILE* f = fopen(DataPath(kFirmware).c_str(), "rb"))
        {
            if (fseek(f, 0x1D, SEEK_SET) == 0 && fread(&st.FirmwareConsole, 1, 1, f) != 1)
                st.FirmwareConsole = 0;
            fclose(f);
        }
        st.FirmwareBootable = fw != 0x20000;
    }

    auto find = [](const char*& name, const char* found) { if (found) name = found; return found != nullptr; };
    const bool bios9i = find(st.DSiBios9File, FindDataFile(kDSiBios9Names, IsDSiBiosSize));
    const bool bios7i = find(st.DSiBios7File, FindDataFile(kDSiBios7Names, IsDSiBiosSize));
    st.DSiBios = bios9i && bios7i;
    st.DSiFirmware = find(st.DSiFirmwareFile, FindDataFile(kDSiFirmwareNames, IsDSiFirmwareSize));
    st.DSiNand = find(st.DSiNandFile, FindDataFile(kDSiNandNames, IsNandSize));
    return st;
}

std::string BiosStatus::Missing(bool dsi) const
{
    std::string m;
    auto add = [&](const std::string& what) { m += (m.empty() ? "" : ", "); m += what; };
    if (dsi)
    {
        if (!DSiBios)
            add(TF("%s and %s (64 KB each)", DSiBios9File, DSiBios7File));
        if (!DSiFirmware)
            add(std::string(DSiFirmwareFile) + " (128 KB)");
        if (!DSiNand)
            add(DSiNandFile);
    }
    else
    {
        if (!DSBios)
            add(T("bios9.bin (4 KB) and bios7.bin (16 KB)"));
        if (!FirmwareSize)
            add("firmware.bin");
        else if (!FirmwareBootable)
            add(T("a bootable firmware.bin (this one is 128 KB, from a DSi or 3DS)"));
    }
    return m;
}

std::string BiosStatus::FirmwareDescription() const
{
    if (!FirmwareSize)
        return T("missing");
    const char* console = ConsoleName(FirmwareConsole);
    char type[16];
    if (!console)
    {
        snprintf(type, sizeof(type), "type %02X", FirmwareConsole);
        console = type;
    }
    return FirmwareBootable ? TF("%u KB, %s", FirmwareSize / 1024, console)
                            : TF("%u KB, %s, cannot boot", FirmwareSize / 1024, console);
}

const char* BiosStatus::ConsoleName(u8 type)
{
    switch (type)
    {
    case Firmware::FirmwareConsoleType::DS: return "DS";
    case Firmware::FirmwareConsoleType::DSLite: return "DS Lite";
    case Firmware::FirmwareConsoleType::DSi: return "DSi";
    case Firmware::FirmwareConsoleType::iQueDS: return "iQue DS";
    case Firmware::FirmwareConsoleType::iQueDSLite: return "iQue DS Lite";
    default: return nullptr;
    }
}

// The DS BIOS and firmware from the data directory when they are all there
// with the right sizes; otherwise the console keeps FreeBIOS and a
// generated firmware, which boot games directly.
static bool LoadDSBios(NDSArgs& args, const BiosStatus& st)
{
    std::unique_ptr<u8[]> bios9, bios7, firmware;
    u32 len9 = 0, len7 = 0, lenfw = 0;
    if (!st.DSExternal() ||
        !ReadWholeFile(DataPath(kBios9), bios9, len9) || len9 != ARM9BIOSSize ||
        !ReadWholeFile(DataPath(kBios7), bios7, len7) || len7 != ARM7BIOSSize ||
        !ReadWholeFile(DataPath(kFirmware), firmware, lenfw) || !IsFirmwareSize(lenfw))
        return false;

    args.ARM9BIOS = std::make_unique<ARM9BIOSImage>();
    memcpy(args.ARM9BIOS->data(), bios9.get(), ARM9BIOSSize);
    args.ARM7BIOS = std::make_unique<ARM7BIOSImage>();
    memcpy(args.ARM7BIOS->data(), bios7.get(), ARM7BIOSSize);
    args.Firmware = Firmware(firmware.get(), lenfw);
    return true;
}

// The Wi-Fi settings, the MAC address and the user of the console's firmware.
// The built-in (generated) firmware keeps only its access points between
// sessions, in wfcsettings.bin; a dump keeps its own, written back whole
// (OnFirmwareWrite). As the Qt frontend's generateFirmware/customizeFirmware.
void Emulator::PrepareFirmware(Firmware& firmware, bool generated, const BootOptions& o)
{
    FileOwn = generated ? nullptr : std::make_unique<OwnFirmwareData>(firmware);
    if (generated)
    {
        constexpr size_t kSize = 3 * (sizeof(Firmware::WifiAccessPoint) + sizeof(Firmware::ExtendedWifiAccessPoint));
        if (FILE* f = fopen(DataPath(kWifiSettings).c_str(), "rb"))
        {
            const bool ok = fread(firmware.GetExtendedAccessPointPosition(), kSize, 1, f) == 1;
            fclose(f);
            if (ok)
                Log(LogLevel::Info, "firmware: Wi-Fi settings from %s\n", kWifiSettings);
            else
            {
                Log(LogLevel::Warn, "firmware: %s could not be read; the default Wi-Fi settings\n", kWifiSettings);
                firmware.GetAccessPoints() = {Firmware::WifiAccessPoint(o.DSi ? 1 : 0), Firmware::WifiAccessPoint(),
                                              Firmware::WifiAccessPoint()};
                firmware.GetExtendedAccessPoints() = {Firmware::ExtendedWifiAccessPoint(),
                                                      Firmware::ExtendedWifiAccessPoint(),
                                                      Firmware::ExtendedWifiAccessPoint()};
            }
        }
    }

    auto& header = firmware.GetHeader();
    const MacAddress own = header.MacAddr;
    const bool replace = generated || !o.DumpMac;
    if (replace)
    {
        MacAddress mac = o.Mac;
        mac[0] &= 0xFC; // not a broadcast or multicast address
        header.MacAddr = mac;
        header.UpdateChecksum();
    }
    if (generated)
        firmware.UpdateChecksums();
    const MacAddress& m = header.MacAddr;
    char dump[96] = "";
    if (!generated)
        snprintf(dump, sizeof(dump), replace ? "; the file keeps its own %02X:%02X:%02X:%02X:%02X:%02X"
                                             : " (config wifi.dump_mac)",
                 own[0], own[1], own[2], own[3], own[4], own[5]);
    Log(LogLevel::Info, "firmware: MAC %02X:%02X:%02X:%02X:%02X:%02X, %s%s\n", m[0], m[1], m[2], m[3], m[4], m[5],
        replace ? "this console's (config wifi.mac)" : "the dump's own", dump);

    if (ApplyUserInfo(firmware, o.User, generated))
        Log(LogLevel::Info, "firmware: user data from the settings, language %d\n",
            firmware.GetEffectiveUserData().Settings & 7);
}

std::string Emulator::FirmwareNickname()
{
    std::unique_ptr<u8[]> data;
    u32 length = 0;
    if (!ReadWholeFile(DataPath(kFirmware), data, length) || !IsFirmwareSize(length))
        return "";
    const Firmware firmware(data.get(), length);
    if (!firmware.Buffer())
        return "";
    const auto& user = firmware.GetEffectiveUserData();
    std::string out;
    for (int i = 0; i < std::min<int>(user.NameLength, 10); i++)
    {
        const char16_t c = user.Nickname[i];
        if (c < 0x80)
            out += (char)c;
        else if (c < 0x800)
        {
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
        }
        else if (c < 0xD800 || c >= 0xE000) // the DS has no characters past the BMP
        {
            out += (char)(0xE0 | (c >> 12));
            out += (char)(0x80 | ((c >> 6) & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

static std::unique_ptr<DSiBIOSImage> LoadDSiBiosFile(const char* name)
{
    std::unique_ptr<u8[]> data;
    u32 len = 0;
    if (!ReadWholeFile(DataPath(name), data, len) || len != DSiBIOSSize)
        return nullptr;
    auto bios = std::make_unique<DSiBIOSImage>();
    memcpy(bios->data(), data.get(), DSiBIOSSize);
    return bios;
}

// A local date and time, and its count of seconds since 1970-01-01 in the
// same (local) time scale: H. Hinnant's days_from_civil / civil_from_days.
namespace
{
struct DateTime
{
    int Year, Month, Day, Hour, Minute, Second;
};
}

static s64 DaysFromCivil(int y, int m, int d)
{
    y -= m <= 2;
    const s64 era = (y >= 0 ? y : y - 399) / 400;
    const s64 yoe = y - era * 400;                                 // [0, 399]
    const s64 doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1; // [0, 365]
    const s64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;         // [0, 146096]
    return era * 146097 + doe - 719468;
}

static s64 ToSeconds(const DateTime& t)
{
    return DaysFromCivil(t.Year, t.Month, t.Day) * 86400 + t.Hour * 3600 + t.Minute * 60 + t.Second;
}

static DateTime FromSeconds(s64 seconds)
{
    s64 days = seconds / 86400;
    s64 rest = seconds % 86400;
    if (rest < 0)
    {
        rest += 86400;
        days--;
    }

    const s64 z = days + 719468;
    const s64 era = (z >= 0 ? z : z - 146096) / 146097;
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;

    DateTime t;
    t.Day = (int)(doy - (153 * mp + 2) / 5 + 1);
    t.Month = (int)(mp < 10 ? mp + 3 : mp - 9);
    t.Year = (int)(yoe + era * 400 + (t.Month <= 2));
    t.Hour = (int)(rest / 3600);
    t.Minute = (int)(rest / 60 % 60);
    t.Second = (int)(rest % 60);
    return t;
}

Emulator::Emulator() = default;

Emulator::~Emulator()
{
    Unload();
}

bool Emulator::CreateConsole(double audioSampleRate, const BootOptions& options,
                             std::unique_ptr<NDSCart::CartCommon> cart, std::string& err)
{
    const BiosStatus st = CheckBios();

    NDSArgs args;
    const bool dsExternal = LoadDSBios(args, st);
#ifdef JIT_ENABLED
    // Fast memory needs memory faults, which kaiHEN does not deliver.
    if (options.JIT)
        args.JIT = JITArgs{.MaxBlockSize = (unsigned)std::clamp(options.JITBlockSize, 1, 32),
                           .LiteralOptimizations = options.JITLiteral,
                           .BranchOptimizations = options.JITBranch,
                           .FastMemory = false};
    else
        args.JIT = std::nullopt;
#else
    args.JIT = std::nullopt;
#endif
    args.OutputSampleRate = audioSampleRate;

    std::string what;
    if (options.DSi)
    {
        // The DSi BIOS and firmware from files when both are there,
        // otherwise FreeBIOS and a generated DSi firmware. The NAND needs
        // the real ARM7 BIOS (its keys), and is optional for direct boot.
        std::unique_ptr<DSiBIOSImage> bios9i, bios7i;
        bool dsiExternal = false;
        if (st.DSiExternal())
        {
            bios9i = LoadDSiBiosFile(st.DSiBios9File);
            bios7i = LoadDSiBiosFile(st.DSiBios7File);
            std::unique_ptr<u8[]> fw;
            u32 fwlen = 0;
            if (bios9i && bios7i && ReadWholeFile(DataPath(st.DSiFirmwareFile), fw, fwlen) && fwlen == 0x20000)
            {
                args.Firmware = Firmware(fw.get(), fwlen);
                dsiExternal = true;
            }
        }
        if (!dsiExternal)
        {
            bios9i = std::make_unique<DSiBIOSImage>(FreeBIOSGetTwlArm9());
            bios7i = std::make_unique<DSiBIOSImage>(FreeBIOSGetTwlArm7());
            args.Firmware = Firmware(1);
        }

        std::optional<DSi_NAND::NANDImage> nand;
        if (dsiExternal && st.DSiNand)
        {
            if (Platform::FileHandle* file = Platform::OpenLocalFile(st.DSiNandFile, Platform::FileMode::ReadWriteExisting))
            {
                DSi_NAND::NANDImage image(file, &(*bios7i)[0x8308]);
                if (image)
                    nand = std::move(image);
                else
                    Log(LogLevel::Warn, "%s could not be read with these DSi BIOS files (%s)\n", st.DSiNandFile,
                        st.DSiBios7File);
            }
            else
                Log(LogLevel::Warn, "%s could not be opened for reading and writing\n", st.DSiNandFile);
        }

        if (!nand && (!options.DirectBoot || !cart))
        {
            err = TF("The DSi menu needs %s in %s", st.Missing(true).c_str(), kDataDir);
            if (st.Missing(true).empty())
                err = TF("%s could not be opened", st.DSiNandFile);
            return false;
        }

        what = std::string("DSi, ") +
               (dsiExternal ? std::string("DSi BIOS and firmware from files (") + st.DSiBios9File + ", " +
                                  st.DSiBios7File + ", " + st.DSiFirmwareFile + ")"
                            : std::string("FreeBIOS")) +
               (nand ? std::string(", NAND ") + st.DSiNandFile : std::string(", no NAND"));
        PrepareFirmware(args.Firmware, !dsiExternal, options);
        FirmwarePath = DataPath(dsiExternal ? st.DSiFirmwareFile : kWifiSettings);
        DSiArgs dsiArgs {
            std::move(args),
            std::move(bios9i),
            std::move(bios7i),
            std::move(nand),
            std::nullopt, // no SD card
            false,        // DSP: low-level emulation
        };
        NDS = std::make_unique<DSi>(std::move(dsiArgs), this);
    }
    else
    {
        what = dsExternal ? "DS, BIOS and firmware from files" : "DS, FreeBIOS and a generated firmware";
        PrepareFirmware(args.Firmware, !dsExternal, options);
        FirmwarePath = DataPath(dsExternal ? kFirmware : kWifiSettings);
        NDS = std::make_unique<melonDS::NDS>(std::move(args), this);
    }
    Log(LogLevel::Info, "Console: %s, JIT %s, at %p\n", what.c_str(),
        options.JIT && JITAvailable() ? "on" : "off", (void*)NDS.get());

    UseJIT = options.JIT && JITAvailable();
    ConsoleDSi = options.DSi;

    LoadRTC(); // NDS::Reset leaves the RTC's registers alone
    // The sound is resampled so that 60 frames make one second of it. The
    // audio clock paces the emulator (Audio::Pace), so it then runs at
    // 60 fps, 0.3% faster than a DS, and each frame stays on the 60 Hz screen
    // for exactly one refresh. Kept across resets (SPU::InitOutput).
    NDS->SPU.SetOutputSkew(kBaseOutputSkew);
    CreateRenderer(options);

    // Same order as the Qt frontend: reset, insert the cart, reset again.
    NDS->Reset();
    if (cart)
    {
        NDS->SetNDSCart(std::move(cart));
        NDS->Reset();
    }
    if (FileOwn)
        FileOwn->Given(NDS->SPI.GetFirmware());
    return true;
}

void Emulator::CreateRenderer(const BootOptions& options)
{
    TimedRenderer = nullptr;
    TimedGL = nullptr;
    RendererInUse = RendererKind::Software;
    RendererScale = 1;
    RendererMessage.clear();

#ifdef OGLRENDERER_ENABLED
    const RendererKind want = options.Renderer;
    if (want != RendererKind::Software)
    {
        const int scale = std::clamp(options.RenderScale, 1, 4);
        const u64 t0 = armGetSystemTick();
        auto renderer = std::make_unique<TimedGLRenderer>(*NDS);
        TimedGLRenderer* gl = renderer.get();
        NDS->SetRenderer(std::move(renderer));
        // GPU::SetRenderer falls back to a software renderer of its own when
        // Init() fails (its shaders do not compile, for one).
        if (&NDS->GetRenderer() == gl)
        {
            RendererSettings settings {
                .ScaleFactor = scale,
                .Threaded = false,
                .HiresCoordinates = false, // compute renderer only
                .BetterPolygons = options.BetterPolygons,
                .EdgeMarking = options.EdgeMarking,
            };
            NDS->GetRenderer().SetRenderSettings(settings);
            TimedGL = gl;
            RendererInUse = want;
            RendererScale = scale;
            Log(LogLevel::Info, "renderer: %s %dx%s%s, started in %.1f ms\n", RendererKindName(want), scale,
                options.BetterPolygons ? ", improved polygon splitting" : "",
                options.EdgeMarking ? "" : ", no outlines",
                armTicksToNs(armGetSystemTick() - t0) / 1e6);
            return;
        }
        Log(LogLevel::Error, "renderer: %s could not start; software instead\n", RendererKindName(want));
        RendererMessage = TF("The %s renderer could not start: software instead", RendererKindName(want));
    }
#else
    if (options.Renderer != RendererKind::Software)
    {
        Log(LogLevel::Warn, "renderer: this build has no OpenGL renderer\n");
        RendererMessage = T("This build has no OpenGL renderer: software instead");
    }
#endif

    auto renderer = std::make_unique<TimedSoftRenderer>(*NDS);
    TimedSoftRenderer* timed = renderer.get();
    NDS->SetRenderer(std::move(renderer));
    TimedRenderer = (&NDS->GetRenderer() == timed) ? timed : nullptr;

    RendererSettings settings {
        .ScaleFactor = 1,
        .Threaded = true,
        .HiresCoordinates = false,
        .BetterPolygons = false,
    };
    NDS->GetRenderer().SetRenderSettings(settings);
    Log(LogLevel::Info, "renderer: software, threaded 3D\n");
}

std::string Emulator::RendererLabel() const
{
    switch (RendererInUse)
    {
    case RendererKind::OpenGL: return "opengl " + std::to_string(RendererScale) + "x";
    default: return "software";
    }
}

RendererStats Emulator::TakeRendererStats()
{
#ifdef OGLRENDERER_ENABLED
    if (TimedGL)
        return TimedGL->TakeStats();
#endif
    return RendererStats();
}

// A ROM in a zip, unzipped into memory (Archive.h). Logs how long it took.
static bool ReadZippedROM(const std::string& path, std::unique_ptr<u8[]>& data, u32& length,
                          const Emulator::LoadProgress& progress, std::string& err)
{
    std::string zipPath, inner;
    Archive::Split(path, zipPath, inner);
    const std::string zipName = FileNameOf(zipPath), romName = FileNameOf(path);

    const u64 start = TimeUS();
    Archive::Zip zip;
    Archive::Member member;
    u64 size = 0;
    bool ok = zip.Open(zipPath) && zip.Find(inner, member);
    const u64 openUS = TimeUS() - start;
    ok = ok && zip.ReadAll(inner, data, size, kMaxROMSize, progress);
    if (!ok)
    {
        const Archive::Error e = zip.LastError();
        Log(LogLevel::Error, "rom: cannot unzip \"%s\" from %s: %s\n", inner.c_str(), zipPath.c_str(),
            Archive::ErrorName(e));
        switch (e)
        {
        case Archive::Error::NotZip: err = TF("%s cannot be read as a zip", zipName.c_str()); break;
        case Archive::Error::NoMember: err = TF("%s is no longer in %s", romName.c_str(), zipName.c_str()); break;
        case Archive::Error::Unsupported:
            err = TF("%s in %s uses a compression that cannot be read here", romName.c_str(), zipName.c_str());
            break;
        case Archive::Error::TooLarge: err = TF("%s is too large for a DS ROM", romName.c_str()); break;
        case Archive::Error::NoMemory: err = TF("Not enough memory to unzip %s", romName.c_str()); break;
        case Archive::Error::Damaged: err = TF("%s in %s is damaged", romName.c_str(), zipName.c_str()); break;
        default: err = TF("Could not read %s", zipName.c_str()); break;
        }
        return false;
    }
    length = (u32)size;
    const double ms = (TimeUS() - start) / 1000.0;
    Log(LogLevel::Info, "rom: unzipped \"%s\" from %s, %u bytes (%s, %llu packed) in %.0f ms, %.0f MB/s\n",
        inner.c_str(), zipName.c_str(), length, member.Method == 0 ? "stored" : "deflate",
        (unsigned long long)member.Packed, ms, ms > 0 ? length / ms / 1000.0 : 0.0);

    // Where the time went: MB/s of the bytes each step handles (the zip's
    // for reading, the ROM's for the rest).
    const Archive::ReadStats& st = zip.LastReadStats();
    auto rate = [](u64 bytes, u64 us) { return us ? bytes / (double)us : 0.0; };
    Log(LogLevel::Info,
        "rom: unzip time: read %.0f ms (%.0f MB/s, %llu reads, %llu seeks), inflate %.0f ms (%.0f MB/s), "
        "crc %.0f ms (%.0f MB/s), progress box %.0f ms (%llu calls), alloc %.1f ms, open %.1f ms\n",
        st.ReadUS / 1000.0, rate(st.ReadBytes, st.ReadUS), (unsigned long long)st.Reads,
        (unsigned long long)st.Seeks, st.InflateUS / 1000.0, rate(length, st.InflateUS), st.CrcUS / 1000.0,
        rate(length, st.CrcUS), st.ProgressUS / 1000.0, (unsigned long long)st.ProgressCalls,
        st.AllocUS / 1000.0, openUS / 1000.0);
    return true;
}

bool Emulator::LoadROM(const std::string& path, double audioSampleRate, const BootOptions& options, std::string& err,
                       const LoadProgress& progress)
{
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    Unload();

    std::unique_ptr<u8[]> romData;
    u32 romLength = 0;
    if (Archive::IsMember(path))
    {
        if (!ReadZippedROM(path, romData, romLength, progress, err))
            return false;
    }
    else
    {
        const u64 start = TimeUS();
        if (!ReadWholeFile(path, romData, romLength))
        {
            err = TF("Could not read %s", FileNameOf(path).c_str());
            return false;
        }
        // To set the unzip times against.
        const double ms = (TimeUS() - start) / 1000.0;
        Log(LogLevel::Info, "rom: read %s, %u bytes in %.0f ms, %.0f MB/s\n", FileNameOf(path).c_str(), romLength,
            ms, ms > 0 ? romLength / ms / 1000.0 : 0.0);
    }

    std::string savePath = SavePathForROM(path);
    std::unique_ptr<u8[]> saveData;
    u32 saveLength = 0;
    if (!RecoverFile(savePath))
    {
        // As a save that cannot be read, below.
        Log(LogLevel::Error, "save: %s could not be put back; the game is not started\n", savePath.c_str());
        err = TF("Could not read %s", FileNameOf(savePath).c_str());
        return false;
    }
    switch (ReadFile(savePath, saveData, saveLength))
    {
    case FileRead::OK:
        Log(LogLevel::Info, "Loaded save %s (%u bytes)\n", savePath.c_str(), saveLength);
        break;
    case FileRead::Missing:
        break;
    case FileRead::Empty: // nothing in it to lose
        Log(LogLevel::Warn, "save: %s is empty; the game starts without a save\n", savePath.c_str());
        break;
    default:
        // The game would start without it, and then write over it.
        Log(LogLevel::Error, "save: %s is there but cannot be read; the game is not started\n", savePath.c_str());
        err = TF("Could not read %s", FileNameOf(savePath).c_str());
        return false;
    }

    // A fast room plays on a DS, but for what only a DSi runs (unit code 3).
    BootOptions o = options;
    if (o.FastRoom && o.DSi && romLength > 0x12 && romData[0x12] != 0x03)
    {
        Log(LogLevel::Info, "ROM: on a DS instead of a DSi, for the fast room\n");
        o.DSi = false;
    }

    // Before ParseROM, which encrypts the secure area of a decrypted dump.
    std::vector<std::string> hashes;
    bool encryptedDump = false;
    if (!o.DSi)
    {
        const u64 start = TimeUS();
        if (std::string hash = Achievements::HashROM(romData.get(), romLength); !hash.empty())
        {
            hashes.push_back(std::move(hash));
            u32 arm9 = 0, first = 0;
            memcpy(&arm9, &romData[0x20], 4);
            if (arm9 >= 0x4000 && arm9 < 0x8000 && arm9 + 4 <= romLength)
            {
                memcpy(&first, &romData[arm9], 4);
                encryptedDump = first != 0xE7FFDEFF && first != 0;
            }
        }
        Log(LogLevel::Info, "rom: hash %s%s, in %.1f ms\n", hashes.empty() ? "none" : hashes[0].c_str(),
            encryptedDump ? " (secure area encrypted)" : "", (TimeUS() - start) / 1000.0);
    }

    NDSCart::NDSCartArgs cartArgs {
        .SDCard = std::nullopt,
        .SRAM = std::move(saveData),
        .SRAMLength = saveLength,
    };

    auto cart = NDSCart::ParseROM(std::move(romData), romLength, this, std::move(cartArgs));
    if (!cart)
    {
        err = TF("%s is not a DS ROM", FileNameOf(path).c_str());
        return false;
    }

    const NDSHeader& header = cart->GetHeader();
    // Unit code 3 is a DSi-only title (DSiWare and DSi-only carts), which a
    // DS cannot start. Code 2 runs on both, even with a DSiWare title ID
    // (00030004): BlocksDS and devkitPro's ndstool give homebrew one by
    // default. Upstream starts anything; this only stops what cannot run.
    const bool dsiOnly = header.UnitCode == 0x03;
    Log(LogLevel::Info, "ROM: \"%.12s\" (%.4s), %u bytes, %s%s, save %u bytes\n",
        header.GameTitle, header.GameCode, romLength,
        dsiOnly ? "DSi only" : (header.IsDSi() ? "DSi-enhanced" : "DS"),
        header.IsDSiWare() ? " (DSiWare title ID)" : "", saveLength);
    if (dsiOnly && !options.DSi)
    {
        err = TF("%s is DSiWare: set Console to DSi in Settings > Emulation", FileNameOf(path).c_str());
        return false;
    }

    // Without the files for the firmware's menu, the game starts directly
    // (the settings screen says so).
    if (!CheckBios().CanBootFirmware(o.DSi))
        o.DirectBoot = true;
    if (!CreateConsole(audioSampleRate, o, std::move(cart), err))
        return false;
    // The sites that list ROMs, and so RetroAchievements, mostly have the
    // decrypted form of a dump whose secure area is still encrypted.
    Hashes = std::move(hashes);
    if (encryptedDump)
        if (std::string hash = HashDecrypted(); !hash.empty())
            Hashes.push_back(std::move(hash));

    // Without a bootable firmware the console must start the game itself.
    const bool direct = o.DirectBoot || NDS->NeedsDirectBoot();
    if (direct)
        NDS->SetupDirectBoot(FileNameOf(path));
    Log(LogLevel::Info, "Boot: %s\n", direct ? "directly" : "through the firmware");
    RomPath = path;
    DirectBooted = direct;
    InsertBootGba(o);
    LoadCheatFile();
    InitHostClock();
    SyncRTC(true);
    NDS->Start();

    // Created last, as in the Qt frontend. The game has not run yet, so any
    // save write the core reports during setup only repeats the loaded file.
    Save = std::make_unique<SaveManager>(savePath);
    Stopped = false;
    StopReasonGba = StopReasonWireless = false;

    Log(LogLevel::Info, "Started %s\n", path.c_str());
    return true;
}

std::string Emulator::HashDecrypted()
{
    NDSCart::CartCommon* cart = NDS->NDSCartSlot.GetCart();
    if (!cart)
        return "";
    const u32 arm9 = cart->GetHeader().ARM9ROMOffset;
    if (arm9 + 0x800 > cart->GetROMLength())
        return "";
    alignas(4) u8 plain[0x800];
    if (NDS->IsLoadedARM7BIOSKnownNative()) // its table is the key
    {
        NDS->NDSCartSlot.DecryptSecureArea(plain);
        // Filled with this throughout when it did not come out right.
        static const u8 kFill[4] = {0xFF, 0xDE, 0xFF, 0xE7};
        bool failed = true;
        for (size_t i = 8; i < sizeof(plain) && failed; i++)
            failed = plain[i] == kFill[i % 4];
        if (failed)
            return "";
    }
    else
    {
        // The console has FreeBIOS, as one of its three files is missing. The
        // ARM7 BIOS file alone has the table, if it is there: as for the list
        // of a game before it starts (RomHash.h), which must not know a game
        // that the game itself then does not.
        memcpy(plain, cart->GetROM() + arm9, sizeof(plain));
        if (!Switch2::DecryptSecureArea(plain, cart->GetHeader().GameCodeAsU32(), DataPath(kBios7)))
            return "";
    }
    // In the cartridge for a moment: nothing runs yet.
    u8* area = const_cast<u8*>(cart->GetROM()) + arm9;
    u8 kept[sizeof(plain)];
    memcpy(kept, area, sizeof(kept));
    memcpy(area, plain, sizeof(plain));
    std::string hash = Achievements::HashROM(cart->GetROM(), cart->GetROMLength());
    memcpy(area, kept, sizeof(kept));
    Log(LogLevel::Info, "rom: hash %s with the secure area decrypted\n", hash.c_str());
    return hash;
}

bool Emulator::BootFirmware(double audioSampleRate, const BootOptions& options, std::string& err)
{
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    Unload();

    const BiosStatus st = CheckBios();
    if (!st.CanBootFirmware(options.DSi))
    {
        err = TF("Booting the firmware needs %s in %s", st.Missing(options.DSi).c_str(), kDataDir);
        return false;
    }

    BootOptions o = options;
    o.DirectBoot = false;
    if (!CreateConsole(audioSampleRate, o, nullptr, err))
        return false;
    if (NDS->NeedsDirectBoot())
    {
        err = T("This firmware cannot boot");
        NDS.reset();
        TimedRenderer = nullptr;
        TimedGL = nullptr;
        return false;
    }

    RomPath.clear();
    Hashes.clear();
    DirectBooted = false;
    InsertBootGba(o);
    InitHostClock();
    SyncRTC(true);
    NDS->Start();
    Stopped = false;
    StopReasonGba = StopReasonWireless = false;
    Log(LogLevel::Info, "Started the %s firmware\n", options.DSi ? "DSi" : "DS");
    return true;
}

void Emulator::Unload()
{
    if (!NDS)
        return;
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    const u64 start = TimeUS();

    NDS->Stop(); // closes the DS's microphone (Mic_Stop)
    HostMic.Shutdown();
    MicOpen = false;
    {
        // The display-capture blocks the console leaves marked: before the
        // fix in GPU.h, a new console placed in this memory crashed in its
        // constructor when one was marked and not yet read back.
        int marked = 0;
        for (u32 b = 0; b < 16; b++)
            if (NDS->GPU.GetCaptureBlock_LCDC(b << 15) >= 0)
                marked++;
        Log(LogLevel::Info, "console: stopping %p, %d of 16 display-capture blocks marked\n", (void*)NDS.get(),
            marked);
    }
    SaveRTC();
    QuickState.reset();
    UndoState.reset();
    CheatFile.reset();
    CheatFilePath.clear();
    RomPath.clear();
    TimedRenderer = nullptr;
    TimedGL = nullptr;
    NDS.reset();
    Log(LogLevel::Info, "console: freed (its renderer too) in %.1f ms\n", (TimeUS() - start) / 1000.0);
    // After the console, so that nothing it reports while shutting down is
    // lost; CloseSave writes whatever is still pending.
    CloseSave(Save);
    CloseSave(GbaSave);
    SaveFailureTold = false;
    GbaInserted = GbaSlotOptions();
    GbaGameTitle.clear();
    GbaNote.clear();
    GuitarKeys = 0;
    RumbleMoved = false;
    MotionValues = kMotionAtRest;
    MotionRead = false;
    FirmwareSave.reset();
    FirmwarePath.clear();
    FileOwn.reset();
}

u64 Emulator::TakeRender2DTicks()
{
#ifdef OGLRENDERER_ENABLED
    if (TimedGL)
        return TimedGL->TakeFrameTicks();
#endif
    return TimedRenderer ? TimedRenderer->TakeDrawTicks() : 0;
}

void Emulator::SetInput(u32 keyMask, bool touching, int touchX, int touchY)
{
    if (!NDS)
        return;

    NDS->SetKeyMask(keyMask);
    if (touching)
        NDS->TouchScreen(touchX, touchY);
    else
        NDS->ReleaseScreen();
}

void Emulator::RunFrame(u64 waitUS)
{
    if (NDS && !Stopped)
    {
        SyncRTC(false);
        // The core's clock for it is steady_clock.
        NDS->RunFrame(waitUS ? (u64)std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch()).count() + waitUS
                             : 0);
    }
}

bool Emulator::CanPollWireless() const { return NDS && !Stopped && NDS->CanPollWMHost(); }
void Emulator::PollWireless() { NDS->PollWMHost(); }
bool Emulator::WirelessOn() const { return NDS && NDS->IsWMActive(); }
bool Emulator::WirelessRefused() const { return NDS && NDS->IsWMRefused(); }

void Emulator::CheckSaveFlush()
{
    // The time this takes (copying a changed save for the writer thread, or
    // waiting while it takes them) is "save" in the frame statistics.
    if (Save)
        Save->CheckFlush();
    if (GbaSave)
        GbaSave->CheckFlush();
    if (FirmwareSave)
        FirmwareSave->CheckFlush();
}

void Emulator::CloseSave(std::unique_ptr<SaveManager>& save)
{
    if (save && !save->Finish())
    {
        LostSaves.push_back(FileNameOf(save->GetPath()));
        SaveFailureTold = false; // it does not work again: it is over
    }
    save.reset();
}

Emulator::SaveNotice Emulator::TakeSaveNotice()
{
    const bool failing = (Save && Save->IsFailing()) || (GbaSave && GbaSave->IsFailing());
    if (failing == SaveFailureTold)
        return SaveNotice::None;
    SaveFailureTold = failing;
    return failing ? SaveNotice::Failed : SaveNotice::Written;
}

void Emulator::OnSaveWrite(const u8* data, u32 length, u32 writeOffset, u32 writeLength)
{
    if (NoSaves)
        return;
    if (Save)
        Save->RequestFlush(data, length, writeOffset, writeLength);
}

void Emulator::OnFirmwareWrite(const Firmware& firmware, u32 writeOffset, u32 writeLength)
{
    if (NoSaves)
        return;
    if (FirmwarePath.empty())
        return;
    if (!FirmwareSave)
    {
        FirmwareSave = std::make_unique<SaveManager>(FirmwarePath);
        Log(LogLevel::Info, "firmware: written by the game; kept in %s\n", FirmwarePath.c_str());
    }

    if (FileOwn)
    {
        // A dump: all of it back to its file (as on PC), but for what is this
        // console's only: its MAC address and the user data of the settings.
        const std::vector<u8> file = FileOwn->ForFile(firmware);
        FirmwareSave->RequestFlush(file.data(), (u32)file.size(), writeOffset, writeLength);
        return;
    }

    // The built-in firmware: its access points only, when the write touches
    // them (the extended ones come just before the others, see the Qt
    // frontend's WriteFirmware).
    const u32 eapStart = firmware.GetExtendedAccessPointOffset();
    const u32 apEnd = firmware.GetWifiAccessPointOffset() + sizeof(firmware.GetAccessPoints());
    if (eapStart <= writeOffset && writeOffset < apEnd)
        FirmwareSave->RequestFlush(firmware.GetExtendedAccessPointPosition(), apEnd - eapStart,
                                   writeOffset - eapStart, writeLength);
}

std::unique_ptr<Savestate> Emulator::MakeState()
{
    auto state = std::make_unique<Savestate>();
    if (state->Error)
        return nullptr;
    if (ProgressToKeep)
        SaveStates::AddProgress(*state, ProgressToKeep());
    if (!NDS->DoSavestate(state.get()) || state->Error)
        return nullptr;
    state->Finish();
    return state;
}

void Emulator::ProgressFrom(const void* state, u32 length)
{
    u32 size = 0;
    const u8* progress = SaveStates::FindProgress(state, length, size);
    if (ProgressKept)
        ProgressKept(progress, size);
}

bool Emulator::QuickSave()
{
    if (!NDS)
        return false;
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    const u64 start = TimeUS();
    auto state = MakeState();
    if (!state)
    {
        Log(LogLevel::Error, "quick save failed\n");
        return false;
    }
    QuickState = std::move(state);
    Log(LogLevel::Info, "quick save: %u KB in %.1f ms\n", QuickState->Length() / 1024, (TimeUS() - start) / 1000.0);
    return true;
}

bool Emulator::QuickLoad()
{
    if (!NDS || !QuickState)
        return false;
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    return LoadStateBuffer(QuickState->Buffer(), QuickState->Length(), "quick load");
}

bool Emulator::LoadStateBuffer(void* data, u32 length, const char* what)
{
    const u64 start = TimeUS();

    // The state to go back to (Undo load, or a state that does not load).
    auto backup = MakeState();
    if (!backup)
    {
        Log(LogLevel::Error, "%s: cannot keep the current state; not loaded\n", what);
        return false;
    }
    const u64 backedUp = TimeUS();

    Savestate state(data, length, false);
    if (state.Error || !NDS->DoSavestate(&state) || state.Error)
    {
        // The console may be half loaded: put the kept state back.
        Savestate undo(backup->Buffer(), backup->Length(), false);
        const bool restored = !undo.Error && NDS->DoSavestate(&undo) && !undo.Error;
        Log(LogLevel::Error, "%s failed; %s\n", what,
            restored ? "the game is back where it was" : "and the game could not be put back");
        return false;
    }
    ProgressFrom(data, length);
    UndoState = std::move(backup);
    Log(LogLevel::Info, "%s: %.1f ms (keeping the earlier state %.1f ms)\n", what,
        (TimeUS() - start) / 1000.0, (backedUp - start) / 1000.0);
    return true;
}

bool Emulator::UndoLoad()
{
    if (!NDS || !UndoState)
        return false;
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    const u64 start = TimeUS();
    Savestate state(UndoState->Buffer(), UndoState->Length(), false);
    if (state.Error || !NDS->DoSavestate(&state) || state.Error)
    {
        Log(LogLevel::Error, "undo load failed\n");
        return false;
    }
    ProgressFrom(UndoState->Buffer(), UndoState->Length());
    UndoState.reset();
    Log(LogLevel::Info, "undo load: %.1f ms\n", (TimeUS() - start) / 1000.0);
    return true;
}

bool Emulator::SaveStateFile(const std::string& path, std::string& err)
{
    if (!NDS)
        return false;
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    const u64 start = TimeUS();
    const auto state = MakeState();
    if (!state)
    {
        err = T(WirelessOn() ? "Not during wireless play" : "The state could not be made");
        return false;
    }
    Log(LogLevel::Info, "save state: made in %.1f ms\n", (TimeUS() - start) / 1000.0);
    return SaveStates::WriteState(path, *state, err);
}

bool Emulator::LoadStateFile(const std::string& path, std::string& err)
{
    if (!NDS)
        return false;
    if (WirelessOn())
    {
        err = T("Not during wireless play");
        return false;
    }
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    const u64 start = TimeUS();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
    {
        err = T("The state file is missing");
        return false;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    // A state holds at least the DS's 4 MB of RAM; the core's states fit in
    // its 32 MB buffer.
    if (size < 16 || size > (long)Savestate::DEFAULT_SIZE * 2)
    {
        fclose(f);
        err = T("This is not a state file");
        return false;
    }
    std::vector<u8> data(size);
    const bool ok = fread(data.data(), size, 1, f) == 1;
    fclose(f);
    if (!ok)
    {
        err = T("The state file could not be read");
        return false;
    }
    Log(LogLevel::Info, "load state: %s, %ld KB read in %.1f ms\n", FileNameOf(path).c_str(), size / 1024,
        (TimeUS() - start) / 1000.0);
    if (!LoadStateBuffer(data.data(), (u32)size, "load state"))
    {
        err = T("This state does not fit this game or this version");
        return false;
    }
    return true;
}

bool Emulator::PlayState(const std::string& path, int seed, int frames, std::string& text, std::string& err)
{
    if (!NDS || Stopped)
    {
        err = "no running game";
        return false;
    }
    std::vector<u8> data;
    if (FILE* f = fopen(path.c_str(), "rb"))
    {
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        data.resize(size > 0 ? size : 0);
        if (data.empty() || fread(data.data(), data.size(), 1, f) != 1)
            data.clear();
        fclose(f);
    }
    if (data.empty())
    {
        err = "cannot read " + path;
        return false;
    }
    Savestate state(data.data(), (u32)data.size(), false);
    if (state.Error || !NDS->DoSavestate(&state) || state.Error)
    {
        err = "the state does not fit this game or this version";
        return false;
    }

    const u64 start = TimeUS();
    MadeUpPlay play(seed);
    static s16 sound[2048 * 2];
    char line[96];
    int i = 0;
    for (; i < frames && !Stopped; i++)
    {
        u32 keys = 0xFFF;
        bool touching = false;
        int x = 0, y = 0;
        play.Next(keys, touching, x, y);
        SetInput(keys, touching, x, y);
        NDS->RunFrame();
        while (NDS->SPU.ReadOutput(sound, 2048) > 0) {}
        void* screens[2] = {};
        if (!NDS->GPU.GetFramebuffers(&screens[0], &screens[1]))
            continue;
        for (int s = 0; s < 2; s++)
        {
            // FNV-1a over R, G, B of every pixel, as the harness (HASHONLY).
            const u32* src = (const u32*)screens[s];
            u64 h = 1469598103934665603ULL;
            for (int p = 0; p < 256 * 192; p++)
            {
                const u32 c = src[p];
                h = (h ^ ((c >> 16) & 0xFF)) * 1099511628211ULL;
                h = (h ^ ((c >> 8) & 0xFF)) * 1099511628211ULL;
                h = (h ^ (c & 0xFF)) * 1099511628211ULL;
            }
            snprintf(line, sizeof(line), "hash %d %s %016llx\n", i, s == 0 ? "top" : "bot", (unsigned long long)h);
            text += line;
        }
    }
    snprintf(line, sizeof(line), "played %d frames in %.1f s%s\n", i, (TimeUS() - start) / 1000000.0,
             Stopped ? ", the console stopped" : "");
    text += line;
    Log(LogLevel::Info, "usb link: %s: %s", FileNameOf(path).c_str(), line);
    return true;
}

bool Emulator::LoadPlace(const std::string& path, std::string& err)
{
    const bool loaded = LoadStateFile(path, err);
    // Undo load would lead to the start of a game that has only just begun.
    UndoState.reset();
    // Every state that is loaded puts its save into the file, here the one it
    // came from: nothing the game wrote.
    if (Save)
        Save->DropSame();
    if (GbaSave)
        GbaSave->DropSame();
    return loaded;
}

u32 Emulator::CartChecksum() const
{
    const NDSCart::CartCommon* cart = NDS ? NDS->NDSCartSlot.GetCart() : nullptr;
    return cart ? cart->Checksum() : 0;
}

bool Emulator::TopScreenRGBA(u8* out) const
{
    if (!NDS)
        return false;
    void* top = nullptr;
    void* bottom = nullptr;
    if (!NDS->GPU.GetFramebuffers(&top, &bottom) || !top)
        return false;
    // The software renderer's framebuffer: B, G, R, X bytes.
    const u8* in = static_cast<const u8*>(top);
    for (int i = 0; i < 256 * 192; i++)
    {
        out[i * 4 + 0] = in[i * 4 + 2];
        out[i * 4 + 1] = in[i * 4 + 1];
        out[i * 4 + 2] = in[i * 4 + 0];
        out[i * 4 + 3] = 255;
    }
    return true;
}

void Emulator::Reset()
{
    if (!NDS)
        return;
    // As the Qt frontend: reset, set the game up again when it started
    // directly, start. The lid opens (NDS::Reset).
    NDS->Reset();
    if (!RomPath.empty() && DirectBooted)
        NDS->SetupDirectBoot(FileNameOf(RomPath));
    SyncRTC(true);
    NDS->Start();
    Stopped = false;
    StopReasonGba = StopReasonWireless = false;
    ApplyCheats();
    Log(LogLevel::Info, "reset\n");
}

void Emulator::SetLidClosed(bool closed)
{
    if (!NDS)
        return;
    NDS->SetLidClosed(closed);
    Log(LogLevel::Info, "lid %s\n", closed ? "closed" : "opened");
}

bool Emulator::LidClosed() const
{
    return NDS && NDS->IsLidClosed();
}

void Emulator::LoadCheatFile()
{
    CheatFile.reset();
    CheatFilePath = PathForROM(RomPath, ".mch");
    if (!FileExists(CheatFilePath))
    {
        ApplyCheats();
        return;
    }
    // ARCodeFile reads the file in its constructor (Error if it is malformed).
    CheatFile = std::make_unique<ARCodeFile>(CheatFilePath);
    if (CheatFile->Error)
    {
        Log(LogLevel::Warn, "cheats: %s could not be read\n", FileNameOf(CheatFilePath).c_str());
        CheatFile.reset();
    }
    else
    {
        const std::vector<ARCode> codes = CheatFile->GetCodes();
        size_t enabled = 0;
        for (const ARCode& c : codes)
            enabled += c.Enabled ? 1 : 0;
        Log(LogLevel::Info, "cheats: %s, %zu codes, %zu enabled\n", FileNameOf(CheatFilePath).c_str(),
            codes.size(), enabled);
    }
    ApplyCheats();
}

void Emulator::SetCheatsEnabled(bool on)
{
    if (on == CheatsOn)
        return;
    CheatsOn = on;
    if (NDS)
        Log(LogLevel::Info, "cheats: %s\n", on ? "on" : "off");
    ApplyCheats();
}

void Emulator::ApplyCheats()
{
    if (!NDS)
        return;
    // All the codes; the engine runs the enabled ones.
    if (CheatsOn && CheatFile)
        NDS->AREngine.Cheats = CheatFile->GetCodes();
    else
        NDS->AREngine.Cheats.clear();
}

bool Emulator::SaveCheats()
{
    if (!CheatFile)
        return false;
    const bool ok = CheatFile->Save();
    if (!ok)
        Log(LogLevel::Error, "cheats: cannot write %s\n", CheatFilePath.c_str());
    else
    {
        const std::vector<ARCode> codes = CheatFile->GetCodes();
        size_t enabled = 0;
        for (const ARCode& c : codes)
            enabled += c.Enabled ? 1 : 0;
        Log(LogLevel::Info, "cheats: saved %s, %zu codes, %zu enabled\n", FileNameOf(CheatFilePath).c_str(),
            codes.size(), enabled);
    }
    return ok;
}

std::vector<std::string> Emulator::CheatDatabasePaths(const std::string& romPath)
{
    std::vector<std::string> paths = {DataPath("usrcheat.dat")};
    const std::string folder = FolderOfROM(romPath); // a zip's folder for a ROM in it
    if (!folder.empty())
        paths.push_back(folder + "/usrcheat.dat");
    paths.push_back("sdmc:/usrcheat.dat");
    return paths;
}

bool Emulator::ImportCheats(std::string& message)
{
    NDSCart::CartCommon* cart = NDS ? NDS->NDSCartSlot.GetCart() : nullptr;
    if (!cart || RomPath.empty() || CheatFilePath.empty())
    {
        message = T("Cheats need a game.");
        return false;
    }

    std::string db;
    for (const std::string& p : CheatDatabasePaths(RomPath))
        if (FileExists(p))
        {
            db = p;
            break;
        }
    if (db.empty())
    {
        message = TF("No usrcheat.dat in %s, next to the ROM or in sdmc:/", kDataDir);
        return false;
    }

    const u64 start = TimeUS();
    ARDatabaseDAT dat(db);
    if (dat.Error)
    {
        Log(LogLevel::Warn, "cheats: %s is not an R4 cheat database or could not be read\n", db.c_str());
        message = TF("%s could not be read as a cheat database", db.c_str());
        return false;
    }

    const NDSHeader& header = cart->GetHeader();
    const std::string gameCode(header.GameCode, 4);
    const u32 checksum = ~CRC32(cart->GetROM(), 0x200, 0);
    ARDatabaseEntryList entries = dat.GetEntriesByGameCode(header.GameCodeAsU32());
    if (entries.empty())
    {
        Log(LogLevel::Info, "cheats: %s (%s) has no entry for %s\n", db.c_str(), dat.GetDBName().c_str(),
            gameCode.c_str());
        message = TF("usrcheat.dat has no codes for this game (%s)", gameCode.c_str());
        return false;
    }
    ARDatabaseEntry* entry = &entries[0];
    bool exact = false;
    for (ARDatabaseEntry& e : entries)
        if (e.Checksum == checksum)
        {
            entry = &e;
            exact = true;
            break;
        }

    // A missing file reads as an empty one (ARCodeFile::Load).
    if (!CheatFile)
        CheatFile = std::make_unique<ARCodeFile>(CheatFilePath);
    CheatFile->Error = false;
    ARCodeEnableMap every; // empty: all the entry's codes
    CheatFile->Import(*entry, every, true);

    const std::vector<ARCode> codes = CheatFile->GetCodes();
    size_t enabled = 0;
    for (const ARCode& c : codes)
        enabled += c.Enabled ? 1 : 0;
    char other[48] = "";
    if (!exact)
        snprintf(other, sizeof(other), " (the ROM's is %08X: another version)", checksum);
    Log(LogLevel::Info,
        "cheats: imported %zu codes (%zu enabled) for %s from %s (%s), entry \"%s\" checksum %08X%s, in %.0f ms\n",
        codes.size(), enabled, gameCode.c_str(), db.c_str(), dat.GetDBName().c_str(), entry->Name.c_str(),
        entry->Checksum, other, (TimeUS() - start) / 1000.0);

    if (!SaveCheats())
    {
        ApplyCheats();
        message = T("The cheat file could not be written");
        return false;
    }
    ApplyCheats();
    message = exact ? TF("Imported %d codes from usrcheat.dat", (int)codes.size())
                    : TF("Imported %d codes from usrcheat.dat (for another version of this game)", (int)codes.size());
    return true;
}

void Emulator::SetMicMode(MicMode mode)
{
    if (mode == MicInput)
        return;
    MicInput = mode;
    if (!MicOpen)
        return;
    if (mode == MicMode::Switch)
        HostMic.Start();
    else
        HostMic.Stop();
}

void Emulator::OnMicStart()
{
    MicOpen = true;
    if (MicInput == MicMode::Switch)
        HostMic.Start();
}

void Emulator::OnMicStop()
{
    MicOpen = false;
    HostMic.Stop();
}

int Emulator::OnMicRead(s16* data, int maxLength)
{
    if (MicInput == MicMode::Off || (!MicBlow && MicInput == MicMode::Blow))
    {
        MicPos = 0;
        memset(data, 0, maxLength * sizeof(s16));
        return maxLength;
    }
    if (!MicBlow)
    {
        MicPos = 0;
        // As the Qt frontend: what the Switch's microphone queued, nothing
        // while it is still opening (the core keeps its last sample);
        // silence when it is not open (it did not open), so that the last
        // sample of a blow does not stay.
        const int got = HostMic.Read(data, maxLength);
        if (got > 0 || HostMic.Capturing())
            return got;
        memset(data, 0, maxLength * sizeof(s16));
        return maxLength;
    }
    if (MicInput == MicMode::Switch)
        HostMic.Skip(maxLength); // what it heard meanwhile is not for later
    constexpr int kLength = sizeof(mic_blow) / sizeof(mic_blow[0]);
    for (int i = 0; i < maxLength; i++)
    {
        data[i] = (s16)mic_blow[MicPos];
        if (++MicPos >= kLength)
            MicPos = 0;
    }
    return maxLength;
}

void Emulator::OnStop(Platform::StopReason reason)
{
    Log(LogLevel::Info, "Console stopped (reason %d)\n", (int)reason);
    StopReasonGba = reason == Platform::StopReason::GBAModeNotSupported;
    StopReasonWireless = reason == Platform::StopReason::WirelessUnsupported;
    Stopped = true;
}

// ---------------------------------------------------------------------------
// The GBA slot

namespace
{

// GBA ROMs are at most 32 MB; GBA saves at most 128 KB (and the 16 bytes of
// the clock that mGBA adds to its .sav files).
constexpr long kMaxGbaROMSize = 32 * 1024 * 1024;
constexpr long kMaxGbaSaveSize = 1024 * 1024;

const char* GbaSaveKind(u32 length)
{
    // As GBACart::CartGame::SetupSave decides it: by the file's size.
    switch (length)
    {
    case 512: return "EEPROM 4 Kbit";
    case 8192: return "EEPROM 64 Kbit";
    case 32768: return "SRAM 32 KB";
    case 65536: return "Flash 64 KB";
    case 128 * 1024: return "Flash 128 KB";
    case 128 * 1024 + 0x10: return "Flash 128 KB, with mGBA's clock data";
    default: return "a size the core does not know: the game sees no save";
    }
}

int AddonType(int kind)
{
    switch (kind)
    {
    case kGbaRumble: return GBAAddon_RumblePak;
    case kGbaExpansion: return GBAAddon_RAMExpansion;
    case kGbaSolar1: return GBAAddon_SolarSensorBoktai1;
    case kGbaSolar2: return GBAAddon_SolarSensorBoktai2;
    case kGbaSolar3: return GBAAddon_SolarSensorBoktai3;
    case kGbaGuitar: return GBAAddon_GuitarGrip;
    case kGbaMotion: return GBAAddon_MotionPakRetail;
    case kGbaMotionHomebrew: return GBAAddon_MotionPakHomebrew;
    default: return 0;
    }
}

const char* AddonName(int kind)
{
    switch (kind)
    {
    case kGbaRumble: return "Rumble Pak";
    case kGbaExpansion: return "Memory Expansion Pak";
    case kGbaSolar1: return "solar sensor (Boktai 1)";
    case kGbaSolar2: return "solar sensor (Boktai 2)";
    case kGbaSolar3: return "solar sensor (Boktai 3)";
    case kGbaGuitar: return "Guitar Grip";
    case kGbaMotion: return "Motion Pack (retail)";
    case kGbaMotionHomebrew: return "Motion Pak (homebrew)";
    default: return "?";
    }
}

}

void Emulator::InsertBootGba(const BootOptions& options)
{
    GbaNote.clear();
    if (options.Gba.Kind == kGbaNone)
        return;
    if (options.DSi)
    {
        Log(LogLevel::Info, "gba: the DSi has no GBA slot; it stays empty\n");
        return;
    }
    std::string err;
    if (!InsertGba(options.Gba, err))
        GbaNote = err;
}

bool Emulator::InsertGba(const GbaSlotOptions& gba, std::string& err)
{
    if (!NDS)
        return false;
    if (ConsoleDSi)
    {
        err = T("The DSi has no GBA slot");
        return false;
    }
    LogImmediateScope immediate; // a crash in here leaves the log up to it (Log.h)
    EjectGba();
    if (gba.Kind == kGbaNone)
        return true;

    if (gba.Kind != kGbaGame)
    {
        auto cart = GBACart::LoadAddon(AddonType(gba.Kind), this);
        if (!cart)
        {
            err = T("The add-on could not be put in the GBA slot");
            return false;
        }
        NDS->SetGBACart(std::move(cart));
        GbaInserted = gba;
        Log(LogLevel::Info, "gba: inserted the %s\n", AddonName(gba.Kind));
        return true;
    }

    if (gba.RomPath.empty())
    {
        err = T("No GBA game chosen: choose its ROM in the menu under GBA slot");
        return false;
    }
    const std::string name = FileNameOf(gba.RomPath);
    const u64 start = TimeUS();
    std::unique_ptr<u8[]> rom;
    u32 romLength = 0;
    if (Archive::IsMember(gba.RomPath))
    {
        std::string zipPath, inner;
        Archive::Split(gba.RomPath, zipPath, inner);
        Archive::Zip zip;
        u64 size = 0;
        if (!zip.Open(zipPath) || !zip.ReadAll(inner, rom, size, kMaxGbaROMSize, {}))
        {
            Log(LogLevel::Error, "gba: cannot unzip \"%s\" from %s: %s\n", inner.c_str(), zipPath.c_str(),
                Archive::ErrorName(zip.LastError()));
            err = TF("Could not read the GBA game %s", name.c_str());
            return false;
        }
        romLength = (u32)size;
    }
    else if (!ReadWholeFile(gba.RomPath, rom, romLength, kMaxGbaROMSize))
    {
        Log(LogLevel::Error, "gba: cannot read %s (missing, empty or over 32 MB)\n", gba.RomPath.c_str());
        err = TF("Could not read the GBA game %s", name.c_str());
        return false;
    }
    // The header's fixed byte (0x96): what GBA ROMs have, and nothing else.
    if (romLength < 0xC0 || rom[0xB2] != 0x96)
    {
        Log(LogLevel::Error, "gba: %s is not a GBA ROM (%u bytes)\n", gba.RomPath.c_str(), romLength);
        err = TF("%s is not a GBA ROM", name.c_str());
        return false;
    }
    char title[13] = {}, code[5] = {};
    memcpy(title, &rom[0xA0], 12);
    memcpy(code, &rom[0xAC], 4);
    for (char* c = title; *c; c++)
        if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7F)
            *c = ' ';
    std::string titleText = title;
    while (!titleText.empty() && titleText.back() == ' ')
        titleText.pop_back();

    const std::string savePath = SavePathForROM(gba.RomPath);
    std::unique_ptr<u8[]> save;
    u32 saveLength = 0;
    if (!RecoverFile(savePath))
    {
        Log(LogLevel::Error, "gba: %s could not be put back\n", savePath.c_str());
        err = TF("Could not read %s", FileNameOf(savePath).c_str());
        return false;
    }
    switch (ReadFile(savePath, save, saveLength, kMaxGbaSaveSize))
    {
    case FileRead::TooLarge: // not a GBA save; it is not written either
        Log(LogLevel::Warn, "gba: %s is too large for a GBA save; not used\n", savePath.c_str());
        break;
    case FileRead::Failed:
        Log(LogLevel::Error, "gba: %s is there but cannot be read\n", savePath.c_str());
        err = TF("Could not read %s", FileNameOf(savePath).c_str());
        return false;
    default:
        break;
    }

    auto cart = GBACart::ParseROM(std::move(rom), romLength, std::move(save), saveLength, this);
    if (!cart)
    {
        err = TF("%s is not a GBA ROM", name.c_str());
        return false;
    }
    NDS->SetGBACart(std::move(cart));
    // Without a save the cartridge has none (the core decides its kind by
    // the file's size), so there is nothing to write.
    if (saveLength)
        GbaSave = std::make_unique<SaveManager>(savePath, savePath + ".bak");
    GbaInserted = gba;
    GbaGameTitle = titleText + " (" + code + ")";
    char saveText[96];
    if (saveLength)
        snprintf(saveText, sizeof(saveText), "%u bytes, %s", saveLength, GbaSaveKind(saveLength));
    else
        snprintf(saveText, sizeof(saveText), "none (the game has no save)");
    Log(LogLevel::Info, "gba: inserted %s: \"%s\" (%s), %u bytes, in %.0f ms; save %s: %s\n", gba.RomPath.c_str(),
        titleText.c_str(), code, romLength, (TimeUS() - start) / 1000.0, savePath.c_str(), saveText);
    return true;
}

void Emulator::EjectGba()
{
    if (NDS && !ConsoleDSi && NDS->GetGBACart())
    {
        NDS->EjectGBACart();
        Log(LogLevel::Info, "gba: slot emptied\n");
    }
    // After the cartridge: its save may still have changes to write.
    CloseSave(GbaSave);
    GbaInserted = GbaSlotOptions();
    GbaGameTitle.clear();
    GuitarKeys = 0;
    RumbleMoved = false;
    MotionValues = kMotionAtRest;
    MotionRead = false;
}

int Emulator::SolarLevel() const
{
    if (!NDS || ConsoleDSi)
        return -1;
    const GBACart::CartCommon* cart = NDS->GetGBACart();
    if (!cart || cart->Type() != GBACart::GameSolarSensor)
        return -1;
    return static_cast<const GBACart::CartGameSolarSensor*>(cart)->GetLightLevel();
}

void Emulator::SetSolarLevel(int level)
{
    if (!NDS || ConsoleDSi)
        return;
    GBACart::CartCommon* cart = NDS->GetGBACart();
    if (!cart || cart->Type() != GBACart::GameSolarSensor)
        return;
    static_cast<GBACart::CartGameSolarSensor*>(cart)->SetLightLevel((u8)std::clamp(level, 0, 10));
}

bool Emulator::GuitarGripInserted() const
{
    if (!NDS || ConsoleDSi)
        return false;
    const GBACart::CartCommon* cart = NDS->GetGBACart();
    return cart && cart->Type() == GBACart::GuitarGrip;
}

bool Emulator::MotionPakInserted() const
{
    if (!NDS || ConsoleDSi)
        return false;
    const GBACart::CartCommon* cart = NDS->GetGBACart();
    return cart && (cart->Type() == GBACart::MotionPakRetail || cart->Type() == GBACart::MotionPakHomebrew);
}

bool Emulator::TakeRumble()
{
    const bool moved = RumbleMoved;
    RumbleMoved = false;
    return moved;
}

void Emulator::OnGbaSaveWrite(const u8* data, u32 length, u32 writeOffset, u32 writeLength)
{
    if (NoSaves)
        return;
    if (GbaSave)
        GbaSave->RequestFlush(data, length, writeOffset, writeLength);
}

void Emulator::OnRumbleStart(u32 ms)
{
    // The Rumble Pak's motor moves each time the game flips its bit; the
    // core then asks for a pulse of 16 ms. A game flips it many times a
    // frame while it rumbles: one "moved" for the frame is enough.
    RumbleMoved = true;
}

void Emulator::OnRumbleStop()
{
}

bool Emulator::OnAddonKey(int key) const
{
    return key >= 0 && key < 4 && (GuitarKeys & (1u << key));
}

float Emulator::OnMotionQuery(int type)
{
    if (!MotionRead)
    {
        MotionRead = true;
        Log(LogLevel::Info, "gba: the game reads the motion pak\n");
    }
    return type >= 0 && type < (int)MotionValues.size() ? MotionValues[type] : 0.f;
}

void Emulator::LoadRTC()
{
    if (FILE* f = fopen(DataPath("rtc.bin").c_str(), "rb"))
    {
        RTC::StateData state;
        if (fread(&state, sizeof(state), 1, f) == 1)
            NDS->RTC.SetState(state);
        fclose(f);
    }

    if (!RTCOffsetLoaded)
    {
        RTCOffsetLoaded = true;
        if (FILE* f = fopen(DataPath("rtc_offset.txt").c_str(), "r"))
        {
            char line[64] = {};
            if (fgets(line, sizeof(line), f))
            {
                char* end = nullptr;
                const long long value = strtoll(line, &end, 10);
                if (end != line)
                    RTCOffset = value;
            }
            fclose(f);
        }
    }
}

void Emulator::SaveRTC()
{
    if (FILE* f = fopen(DataPath("rtc.bin").c_str(), "wb"))
    {
        RTC::StateData state;
        NDS->RTC.GetState(state);
        fwrite(&state, sizeof(state), 1, f);
        fclose(f);
    }

    if (RTCOffsetChanged)
    {
        if (FILE* f = fopen(DataPath("rtc_offset.txt").c_str(), "w"))
        {
            fprintf(f, "%lld\n", (long long)RTCOffset);
            fclose(f);
            RTCOffsetChanged = false;
        }
    }

    if (RTCCatchUps || RTCStepsBack)
        Log(LogLevel::Info, "rtc: %u corrections forward (largest %lld s), %u back by a second\n",
            RTCCatchUps, (long long)RTCLargestCatchUp, RTCStepsBack);
}

// The user system clock is the Switch's own clock (set in System Settings or
// from the network). The time zone's offset is read once per game, so a
// daylight saving change during a game shows from the next one.
void Emulator::InitHostClock()
{
    RTCCatchUps = RTCStepsBack = 0;
    RTCLargestCatchUp = 0;

    u64 utc = 0;
    TimeCalendarTime cal = {};
    TimeCalendarAdditionalInfo info = {};
    Result rc = timeGetCurrentTime(TimeType_Default, &utc);
    if (R_SUCCEEDED(rc))
        rc = timeToCalendarTimeWithMyRule(utc, &cal, &info);
    HostClockOK = R_SUCCEEDED(rc);
    if (!HostClockOK)
    {
        Log(LogLevel::Warn, "rtc: cannot read the Switch's clock (0x%x); the DS clock runs on its own\n", rc);
        return;
    }
    TimeZoneOffset = info.offset;

    // What reading the clock costs, since SyncRTC does it every frame.
    u64 maxTicks = 0, totalTicks = 0;
    constexpr int kReads = 16;
    for (int i = 0; i < kReads; i++)
    {
        const u64 start = armGetSystemTick();
        timeGetCurrentTime(TimeType_Default, &utc);
        const u64 ticks = armGetSystemTick() - start;
        totalTicks += ticks;
        if (ticks > maxTicks)
            maxTicks = ticks;
    }

    char name[sizeof(info.timezoneName) + 1] = {};
    memcpy(name, info.timezoneName, sizeof(info.timezoneName));
    const s32 tz = info.offset < 0 ? -info.offset : info.offset;
    Log(LogLevel::Info, "rtc: Switch time %04u-%02u-%02u %02u:%02u:%02u %s (UTC%c%02d:%02d%s) | "
        "DS clock is Switch time %+lld s | clock read avg %.1f max %.1f us\n",
        cal.year, cal.month, cal.day, cal.hour, cal.minute, cal.second, name,
        info.offset < 0 ? '-' : '+', tz / 3600, tz / 60 % 60, info.DST ? ", DST" : "",
        (long long)RTCOffset, armTicksToNs(totalTicks) / 1000.0 / kReads, armTicksToNs(maxTicks) / 1000.0);
}

bool Emulator::HostLocalSeconds(s64& out) const
{
    u64 utc = 0;
    if (!HostClockOK || R_FAILED(timeGetCurrentTime(TimeType_Default, &utc)))
        return false;
    out = (s64)utc + TimeZoneOffset;
    return true;
}

// The RTC counts seconds itself in emulated time, which runs 0.3% fast (60
// frames a second instead of 59.83) and stops while the emulator does. It is
// left alone while it shows the Switch's second or the next one, so that it
// never flickers between two seconds as resetting it every frame would; it
// steps back one second about every six minutes instead.
void Emulator::SyncRTC(bool force)
{
    s64 host = 0;
    if (!HostLocalSeconds(host))
        return;
    const s64 target = host + RTCOffset;

    DateTime now;
    NDS->RTC.GetDateTime(now.Year, now.Month, now.Day, now.Hour, now.Minute, now.Second);
    const s64 shown = ToSeconds(now);

    s64 set = target;
    if (!force)
    {
        if (shown >= target && shown <= target + 1)
            return;
        if (shown == target + 2)
        {
            set = target + 1;
            RTCStepsBack++;
        }
        else if (shown > target + 2)
        {
            // Not the drift: the Switch's clock was set back during the game.
            Log(LogLevel::Info, "rtc: %lld s ahead of the Switch's time, set back\n",
                (long long)(shown - target));
        }
        else
        {
            const s64 behind = target - shown;
            RTCCatchUps++;
            if (behind > RTCLargestCatchUp)
                RTCLargestCatchUp = behind;
            if (behind >= 2)
                Log(LogLevel::Info, "rtc: %lld s behind the Switch's time, caught up\n", (long long)behind);
        }
    }

    const DateTime t = FromSeconds(set);
    NDS->RTC.SetDateTime(t.Year, t.Month, t.Day, t.Hour, t.Minute, t.Second);
}

void Emulator::OnRTCWrite(int year, int month, int day, int hour, int minute, int second)
{
    if (NoSaves)
        return;
    s64 host = 0;
    if (!HostLocalSeconds(host))
        return;

    RTCOffset = ToSeconds(DateTime{year, month, day, hour, minute, second}) - host;
    RTCOffsetChanged = true;
    Log(LogLevel::Info, "rtc: the game set the clock to %04d-%02d-%02d %02d:%02d:%02d (Switch time %+lld s)\n",
        year, month, day, hour, minute, second, (long long)RTCOffset);
}

bool Emulator::JITAvailable()
{
#ifdef JIT_ENABLED
    return true;
#else
    return false;
#endif
}

JITStats Emulator::TakeJITStats()
{
    JITStats out;
#ifdef JIT_ENABLED
    const ARMJIT_Global::CodeMemStats s = ARMJIT_Global::TakeCodeMemStats();
    out.Available = true;
    out.Publishes = s.Requests;
    out.Bytes = s.Bytes;
    out.TotalUS = armTicksToNs(s.Ticks) / 1000;
    out.MaxUS = armTicksToNs(s.MaxTicks) / 1000;
    out.Failures = s.Failures;
#endif
    return out;
}

void Emulator::ShutdownJIT()
{
#ifdef JIT_ENABLED
    ARMJIT_Global::ShutdownCodeMem();
#endif
}

}

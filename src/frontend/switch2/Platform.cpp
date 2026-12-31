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

// The core's platform interface (src/Platform.h) for Switch 2, on libounce.
// Files go through newlib stdio, threads and locks through the libnx kernel
// API so that worker threads can be placed on other cores.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>

#include <switch.h>

#include "Platform.h"
#include "SPI_Firmware.h"

#include "Emulator.h"
#include "Log.h"
#include "Network.h"
#include "Util.h"

#include "MPInterface.h"
#include "Net.h"

namespace melonDS::Platform
{

static Switch2::Emulator* EmulatorFor(void* userdata)
{
    return static_cast<Switch2::Emulator*>(userdata);
}

void SignalStop(StopReason reason, void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnStop(reason);
}

// ---------------------------------------------------------------------------
// Files

static std::string ModeString(FileMode mode, bool fileExists)
{
    std::string s;

    if (mode & FileMode::Append)
        s += 'a';
    else if (!(mode & FileMode::Write))
        s += 'r';
    else if (mode & FileMode::NoCreate)
        s += 'r';
    else if ((mode & FileMode::Preserve) && fileExists)
        s += 'r';
    else
        s += 'w';

    if ((mode & FileMode::ReadWrite) == FileMode::ReadWrite)
        s += '+';

    if (!(mode & FileMode::Text))
        s += 'b';

    return s;
}

static FILE* ToFILE(FileHandle* file)
{
    return reinterpret_cast<FILE*>(file);
}

FileHandle* OpenFile(const std::string& path, FileMode mode)
{
    if ((mode & (FileMode::ReadWrite | FileMode::Append)) == FileMode::None)
    {
        Log(LogLevel::Error, "Attempted to open \"%s\" in neither read nor write mode (FileMode 0x%x)\n", path.c_str(), mode);
        return nullptr;
    }

    bool exists = FileExists(path);
    if ((mode & FileMode::NoCreate) && !exists)
        return nullptr;

    std::string modeString = ModeString(mode, exists);
    FILE* f = fopen(path.c_str(), modeString.c_str());
    if (!f)
    {
        Log(LogLevel::Debug, "Failed to open \"%s\" (mode \"%s\")\n", path.c_str(), modeString.c_str());
        return nullptr;
    }

    return reinterpret_cast<FileHandle*>(f);
}

std::string GetLocalFilePath(const std::string& filename)
{
    // Absolute paths ("sdmc:/..." or "/...") are used as they are.
    if (filename.find(":/") != std::string::npos || (!filename.empty() && filename[0] == '/'))
        return filename;

    return Switch2::DataPath(filename);
}

FileHandle* OpenLocalFile(const std::string& path, FileMode mode)
{
    return OpenFile(GetLocalFilePath(path), mode);
}

bool FileExists(const std::string& name)
{
    return Switch2::FileExists(name);
}

bool LocalFileExists(const std::string& name)
{
    return Switch2::FileExists(GetLocalFilePath(name));
}

bool CheckFileWritable(const std::string& filepath)
{
    if (Switch2::FileExists(filepath))
    {
        FILE* f = fopen(filepath.c_str(), "ab");
        if (!f)
            return false;
        fclose(f);
        return true;
    }

    // Create the file to check, then remove it again.
    FILE* f = fopen(filepath.c_str(), "wb");
    if (!f)
        return false;
    fclose(f);
    remove(filepath.c_str());
    return true;
}

bool CheckLocalFileWritable(const std::string& filepath)
{
    return CheckFileWritable(GetLocalFilePath(filepath));
}

bool CloseFile(FileHandle* file)
{
    return fclose(ToFILE(file)) == 0;
}

bool IsEndOfFile(FileHandle* file)
{
    return feof(ToFILE(file)) != 0;
}

bool FileReadLine(char* str, int count, FileHandle* file)
{
    return fgets(str, count, ToFILE(file)) != nullptr;
}

u64 FilePosition(FileHandle* file)
{
    return (u64)ftell(ToFILE(file));
}

bool FileSeek(FileHandle* file, s64 offset, FileSeekOrigin origin)
{
    int whence = SEEK_SET;
    if (origin == FileSeekOrigin::Current)
        whence = SEEK_CUR;
    else if (origin == FileSeekOrigin::End)
        whence = SEEK_END;

    return fseek(ToFILE(file), (long)offset, whence) == 0;
}

void FileRewind(FileHandle* file)
{
    rewind(ToFILE(file));
}

u64 FileRead(void* data, u64 size, u64 count, FileHandle* file)
{
    return fread(data, size, count, ToFILE(file));
}

bool FileFlush(FileHandle* file)
{
    return fflush(ToFILE(file)) == 0;
}

u64 FileWrite(const void* data, u64 size, u64 count, FileHandle* file)
{
    return fwrite(data, size, count, ToFILE(file));
}

u64 FileWriteFormatted(FileHandle* file, const char* fmt, ...)
{
    if (!fmt)
        return 0;

    va_list args;
    va_start(args, fmt);
    int ret = vfprintf(ToFILE(file), fmt, args);
    va_end(args);
    return ret < 0 ? 0 : (u64)ret;
}

u64 FileLength(FileHandle* file)
{
    FILE* f = ToFILE(file);
    long pos = ftell(f);
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, pos, SEEK_SET);
    return (u64)len;
}

// ---------------------------------------------------------------------------
// Log

void Log(LogLevel level, const char* fmt, ...)
{
    if (!fmt)
        return;

#ifndef MELONDS_SWITCH2_DEBUG_LOG
    if (level == LogLevel::Debug)
        return;
#endif

    char text[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    const char* tag = "";
    if (level == LogLevel::Warn)
        tag = "warning: ";
    else if (level == LogLevel::Error)
        tag = "error: ";
    Switch2::LogPrint("%s%s", tag, text);
}

// ---------------------------------------------------------------------------
// Threads and synchronization

struct ThreadData
{
    ::Thread Handle;
    std::function<void()> Func;
};

static void ThreadEntry(void* arg)
{
    static_cast<ThreadData*>(arg)->Func();
}

constexpr size_t kThreadStackSize = 1024 * 1024;
constexpr int kThreadPriority = 0x2C; // same as the main thread

Thread* Thread_Create(std::function<void()> func)
{
    auto* data = new ThreadData;
    data->Func = std::move(func);

    int core = Switch2::NextWorkerCore();
    Result rc = threadCreate(&data->Handle, ThreadEntry, data, nullptr, kThreadStackSize, kThreadPriority, core);
    if (R_FAILED(rc) && core != -2)
    {
        Log(LogLevel::Warn, "threadCreate on core %d failed (0x%x); using the default core\n", core, rc);
        core = -2;
        rc = threadCreate(&data->Handle, ThreadEntry, data, nullptr, kThreadStackSize, kThreadPriority, core);
    }

    if (R_FAILED(rc) || R_FAILED(threadStart(&data->Handle)))
    {
        Log(LogLevel::Error, "threadCreate failed (0x%x)\n", rc);
        delete data;
        return nullptr;
    }

    Log(LogLevel::Info, "core thread started on core %d, priority 0x%x\n", core, kThreadPriority);
    // The core creates and frees its threads on the emulation (main) thread.
    Switch2::RegisterThread("core", data->Handle.handle, core);
    return reinterpret_cast<Thread*>(data);
}

void Thread_Free(Thread* thread)
{
    if (!thread)
        return;

    auto* data = reinterpret_cast<ThreadData*>(thread);
    Switch2::UnregisterThread(data->Handle.handle);
    threadWaitForExit(&data->Handle);
    threadClose(&data->Handle);
    delete data;
}

void Thread_Wait(Thread* thread)
{
    if (thread)
        threadWaitForExit(&reinterpret_cast<ThreadData*>(thread)->Handle);
}

struct SemaphoreData
{
    ::Mutex Lock;
    ::CondVar Cond;
    int Count;
};

Semaphore* Semaphore_Create()
{
    auto* sema = new SemaphoreData;
    mutexInit(&sema->Lock);
    condvarInit(&sema->Cond);
    sema->Count = 0;
    return reinterpret_cast<Semaphore*>(sema);
}

void Semaphore_Free(Semaphore* sema)
{
    delete reinterpret_cast<SemaphoreData*>(sema);
}

void Semaphore_Reset(Semaphore* sema)
{
    auto* s = reinterpret_cast<SemaphoreData*>(sema);
    mutexLock(&s->Lock);
    s->Count = 0;
    mutexUnlock(&s->Lock);
}

// The main thread's time blocked in the semaphores goes to the statistics
// (see Switch2::AddMainThreadWait); only waits that actually block count.

void Semaphore_Wait(Semaphore* sema)
{
    auto* s = reinterpret_cast<SemaphoreData*>(sema);
    mutexLock(&s->Lock);
    if (s->Count == 0)
    {
        const u64 start = armGetSystemTick();
        while (s->Count == 0)
            condvarWait(&s->Cond, &s->Lock);
        if (Switch2::IsMainThread())
            Switch2::AddMainThreadWait(armGetSystemTick() - start);
    }
    s->Count--;
    mutexUnlock(&s->Lock);
}

bool Semaphore_TryWait(Semaphore* sema, int timeout_ms)
{
    auto* s = reinterpret_cast<SemaphoreData*>(sema);
    mutexLock(&s->Lock);

    if (s->Count == 0 && timeout_ms > 0)
    {
        const u64 start = armGetSystemTick();
        u64 deadline = Switch2::TimeUS() + (u64)timeout_ms * 1000;
        while (s->Count == 0)
        {
            u64 now = Switch2::TimeUS();
            if (now >= deadline)
                break;
            condvarWaitTimeout(&s->Cond, &s->Lock, (deadline - now) * 1000);
        }
        if (Switch2::IsMainThread())
            Switch2::AddMainThreadWait(armGetSystemTick() - start);
    }

    bool acquired = s->Count > 0;
    if (acquired)
        s->Count--;

    mutexUnlock(&s->Lock);
    return acquired;
}

void Semaphore_Post(Semaphore* sema, int count)
{
    if (count <= 0)
        return;

    auto* s = reinterpret_cast<SemaphoreData*>(sema);
    mutexLock(&s->Lock);
    s->Count += count;
    mutexUnlock(&s->Lock);
    condvarWakeAll(&s->Cond);
}

Mutex* Mutex_Create()
{
    auto* mutex = new ::Mutex;
    mutexInit(mutex);
    return reinterpret_cast<Mutex*>(mutex);
}

void Mutex_Free(Mutex* mutex)
{
    delete reinterpret_cast<::Mutex*>(mutex);
}

void Mutex_Lock(Mutex* mutex)
{
    mutexLock(reinterpret_cast<::Mutex*>(mutex));
}

void Mutex_Unlock(Mutex* mutex)
{
    mutexUnlock(reinterpret_cast<::Mutex*>(mutex));
}

bool Mutex_TryLock(Mutex* mutex)
{
    return mutexTryLock(reinterpret_cast<::Mutex*>(mutex));
}

void Sleep(u64 usecs)
{
    svcSleepThread((s64)usecs * 1000);
}

u64 GetMSCount()
{
    return Switch2::TimeMS();
}

u64 GetUSCount()
{
    return Switch2::TimeUS();
}

// ---------------------------------------------------------------------------
// Saves

void WriteNDSSave(const u8* savedata, u32 savelen, u32 writeoffset, u32 writelen, void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnSaveWrite(savedata, savelen, writeoffset, writelen);
}

void WriteGBASave(const u8* savedata, u32 savelen, u32 writeoffset, u32 writelen, void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnGbaSaveWrite(savedata, savelen, writeoffset, writelen);
}

void WriteFirmware(const Firmware& firmware, u32 writeoffset, u32 writelen, void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnFirmwareWrite(firmware, writeoffset, writelen);
}

void WriteDateTime(int year, int month, int day, int hour, int minute, int second, void* userdata)
{
    // The game set the clock: keep it as an offset from the Switch's time.
    if (userdata)
        EmulatorFor(userdata)->OnRTCWrite(year, month, day, hour, minute, second);
}

// ---------------------------------------------------------------------------
// Local multiplayer: the MP interface (Network.h), LAN during a session,
// otherwise upstream's dummy (no other players). One DS: instance 0.

// The calls, timed for Network's log line during a session.
template <typename F>
static auto TimedMP(Switch2::Network::MPCall call, F&& f)
{
    const u64 start = Switch2::TimeUS();
    const auto result = f();
    Switch2::Network::NoteMPCall(call, Switch2::TimeUS() - start);
    return result;
}

void MP_Begin(void* userdata) { MPInterface::Get().Begin(0); }
void MP_End(void* userdata) { MPInterface::Get().End(0); }

int MP_SendPacket(u8* data, int len, u64 timestamp, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Send, [&] { return MPInterface::Get().SendPacket(0, data, len, timestamp); });
}

// The core asks for packets every 512 us of emulated time, and in a session
// each ask is a service of ENet: 1644 asks a second at 34 us, 5.6% of the
// main thread in Pokemon's Union Room (docs/SWITCH2-WIFI.md). While none
// comes, at most one ask a real millisecond goes through; after a packet the
// next one goes at once (there may be more).
static u64 NextRecvUS = 0;

int MP_RecvPacket(u8* data, u64* timestamp, void* userdata)
{
    if (!Switch2::Network::InSession())
        return MPInterface::Get().RecvPacket(0, data, timestamp);
    const u64 start = Switch2::TimeUS();
    if (start < NextRecvUS)
    {
        Switch2::Network::NoteMPCall(Switch2::Network::MPCall::Skipped, 0);
        return 0;
    }
    const int got = MPInterface::Get().RecvPacket(0, data, timestamp);
    const u64 end = Switch2::TimeUS();
    Switch2::Network::NoteMPCall(Switch2::Network::MPCall::Receive, end - start);
    NextRecvUS = got > 0 ? 0 : end + 1000;
    return got;
}

int MP_SendCmd(u8* data, int len, u64 timestamp, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Send, [&] { return MPInterface::Get().SendCmd(0, data, len, timestamp); });
}

int MP_SendReply(u8* data, int len, u64 timestamp, u16 aid, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Send,
                   [&] { return MPInterface::Get().SendReply(0, data, len, timestamp, aid); });
}

int MP_SendAck(u8* data, int len, u64 timestamp, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Send, [&] { return MPInterface::Get().SendAck(0, data, len, timestamp); });
}

int MP_RecvHostPacket(u8* data, u64* timestamp, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Receive,
                   [&] { return MPInterface::Get().RecvHostPacket(0, data, timestamp); });
}

// The host waits here for its clients' replies (up to the MP interface's
// timeout, 25 ms): the call that slows a session down.
u16 MP_RecvReplies(u8* data, u64 timestamp, u16 aidmask, void* userdata)
{
    const u64 start = Switch2::TimeUS();
    const u16 got = MPInterface::Get().RecvReplies(0, data, timestamp, aidmask);
    Switch2::Network::NoteMPCall(Switch2::Network::MPCall::Replies, Switch2::TimeUS() - start,
                                 (got & aidmask) != aidmask);
    return got;
}

// WMService (fast rooms): what the games' wireless libraries exchange. The
// interface answers "no such room" outside of one, and the DS's own wireless
// hardware is used.
WMServiceInfo MP_WMInfo(void* userdata)
{
    return MPInterface::Get().GetWMServiceInfo();
}

// The core stops the game right after this, and OnStop says why. The room
// stays: another game can be started in it.
void MP_WMAbort(void* userdata) {}

u16 MP_WMSend(u16 peers, const u8* data, u16 length, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Send,
                   [&] { return MPInterface::Get().SendWMService(peers, data, length); });
}

int MP_WMReceive(WMServicePacket& packet, void* userdata)
{
    return TimedMP(Switch2::Network::MPCall::Receive, [&] { return MPInterface::Get().ReceiveWMService(packet); });
}

void MP_WMReset(void* userdata)
{
    MPInterface::Get().ResetWMService();
}

// The DS's traffic through melonAP: to the internet through libslirp, as on
// PC. The first frame starts it (most games never send one); if it cannot
// start, the frames go nowhere (an access point without a network).

int Net_SendPacket(u8* data, int len, void* userdata)
{
    if (!Switch2::Network::EnsureInternet())
        return len;
    const u64 start = Switch2::TimeUS();
    Switch2::Network::DSNet().SendPacket(data, len, 0);
    Switch2::Network::NoteInternetSend(data, len, Switch2::TimeUS() - start);
    return len;
}

// melonAP asks every 512 us of emulated time while the DS is connected to
// it (and again after each frame): each ask polls libslirp's sockets.
int Net_RecvPacket(u8* data, void* userdata)
{
    if (!Switch2::Network::InternetOn())
        return 0;
    const u64 start = Switch2::TimeUS();
    const int got = Switch2::Network::DSNet().RecvPacket(data, 0);
    Switch2::Network::NoteInternetRecv(data, got, Switch2::TimeUS() - start);
    return got;
}

// ---------------------------------------------------------------------------
// The microphone: the emulator's (Emulator::OnMic*). Camera, AAC (DSi),
// add-ons: not supported yet.

void Camera_Start(int num, void* userdata) {}
void Camera_Stop(int num, void* userdata) {}

void Camera_CaptureFrame(int num, u32* frame, int width, int height, bool yuv, void* userdata)
{
    // Black in either format (YUV black is Y=0, U=V=0x80).
    u32 black = yuv ? 0x80008000 : 0xFF000000;
    int count = yuv ? (width * height) / 2 : width * height;
    for (int i = 0; i < count; i++)
        frame[i] = black;
}

void Mic_Start(void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnMicStart();
}

void Mic_Stop(void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnMicStop();
}

int Mic_ReadInput(s16* data, int maxlength, void* userdata)
{
    return userdata ? EmulatorFor(userdata)->OnMicRead(data, maxlength) : 0;
}

AACDecoder* AAC_Init() { return nullptr; }
void AAC_DeInit(AACDecoder* dec) {}
bool AAC_Configure(AACDecoder* dec, int frequency, int channels) { return false; }
bool AAC_DecodeFrame(AACDecoder* dec, const void* input, int inputlen, void* output, int outputlen) { return false; }

// The GBA slot's add-ons (Emulator::InsertGba).
bool Addon_KeyDown(KeyType type, void* userdata)
{
    return userdata && EmulatorFor(userdata)->OnAddonKey((int)type);
}

void Addon_RumbleStart(u32 len, void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnRumbleStart(len);
}

void Addon_RumbleStop(void* userdata)
{
    if (userdata)
        EmulatorFor(userdata)->OnRumbleStop();
}

float Addon_MotionQuery(MotionQueryType type, void* userdata)
{
    return userdata ? EmulatorFor(userdata)->OnMotionQuery((int)type) : 0.0f;
}

// ---------------------------------------------------------------------------
// Dynamic libraries: Horizon homebrew has none.

DynamicLibrary* DynamicLibrary_Load(const char* lib) { return nullptr; }
void DynamicLibrary_Unload(DynamicLibrary* lib) {}
void* DynamicLibrary_LoadFunction(DynamicLibrary* lib, const char* name) { return nullptr; }

}

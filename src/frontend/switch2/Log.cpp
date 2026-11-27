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

#include "Log.h"

#include <stdio.h>
#include <string.h>
#include <string>

#include <switch.h>

#include "Util.h"

namespace Switch2
{

namespace
{

// Text waiting for the writer thread. Beyond this, new text is dropped (and
// counted) rather than letting memory grow while the SD card is stalled.
constexpr size_t kMaxPending = 1024 * 1024;

// The writer wakes this often, or earlier when this much text is waiting.
constexpr u64 kWriteIntervalNs = 250'000'000ULL;
constexpr size_t kWakeThreshold = 64 * 1024;

constexpr int kWriterPriority = 0x3B; // below every emulation thread

::Mutex Lock;
::Mutex WriteLock; // held while text is taken and written, so that it stays in order
::CondVar Wake;
bool Immediate = false;
std::string Pending;    // guarded by Lock
size_t DroppedBytes = 0; // guarded by Lock
bool AtLineStart = true; // guarded by Lock
bool Running = false;   // guarded by Lock

bool Started = false;
::Thread Writer;
FILE* Out = nullptr;
bool OwnsOut = false;

void WriteOut(const std::string& text, size_t dropped)
{
    if (dropped)
        fprintf(Out, "[log] %zu bytes of log text were dropped\n", dropped);
    if (!text.empty())
        fwrite(text.data(), 1, text.size(), Out);
    fflush(Out);
}

void WriterMain(void*)
{
    std::string chunk;
    for (;;)
    {
        mutexLock(&Lock);
        if (Running && Pending.empty())
            condvarWaitTimeout(&Wake, &Lock, kWriteIntervalNs);
        mutexUnlock(&Lock);

        mutexLock(&WriteLock);
        mutexLock(&Lock);
        chunk.swap(Pending);
        size_t dropped = DroppedBytes;
        DroppedBytes = 0;
        bool running = Running;
        mutexUnlock(&Lock);
        if (!chunk.empty() || dropped)
            WriteOut(chunk, dropped);
        mutexUnlock(&WriteLock);
        chunk.clear();

        if (!running)
            break;
    }
}

// Appends text, putting the time in front of each line. Lock must be held.
void AppendLocked(const char* text)
{
    char stamp[24];
    const u64 us = TimeUS();
    snprintf(stamp, sizeof(stamp), "[%6u.%03u] ", (unsigned)(us / 1000000), (unsigned)((us / 1000) % 1000));

    for (const char* p = text; *p; )
    {
        if (AtLineStart)
            Pending += stamp;

        const char* nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
        Pending.append(p, len);
        AtLineStart = nl != nullptr;
        p += len;
    }
}

}

void LogInit(bool toStdout)
{
    mutexInit(&Lock);
    mutexInit(&WriteLock);
    condvarInit(&Wake);
    Immediate = true;
    Pending.reserve(kWakeThreshold * 2);

    if (!toStdout)
    {
        Out = fopen(DataPath("melonDS.log").c_str(), "w");
        OwnsOut = Out != nullptr;
    }
    if (!Out)
        Out = stdout;

    Running = true;
    int core = NextWorkerCore();
    if (R_FAILED(threadCreate(&Writer, WriterMain, nullptr, nullptr, 0x10000, kWriterPriority, core)) ||
        R_FAILED(threadStart(&Writer)))
    {
        // Without the thread, messages are written as they come.
        Running = false;
        return;
    }
    Started = true;
    RegisterThread("log", Writer.handle, core);
}

void LogShutdown()
{
    if (Started)
    {
        mutexLock(&Lock);
        Running = false;
        mutexUnlock(&Lock);
        condvarWakeAll(&Wake);
        UnregisterThread(Writer.handle);
        threadWaitForExit(&Writer);
        threadClose(&Writer);
        Started = false;
    }

    // Anything logged while the writer was stopping.
    if (Out)
    {
        WriteOut(Pending, DroppedBytes);
        Pending.clear();
        DroppedBytes = 0;
        if (OwnsOut)
            fclose(Out);
    }
    Out = nullptr;
    OwnsOut = false;
}

void LogPrintV(const char* fmt, va_list args)
{
    char text[1024];
    int len = vsnprintf(text, sizeof(text), fmt, args);
    if (len < 0)
        return;

    if (!Started)
    {
        // Before LogInit or after LogShutdown.
        fputs(text, Out ? Out : stdout);
        return;
    }

    mutexLock(&Lock);
    if (Pending.size() >= kMaxPending)
        DroppedBytes += (size_t)len;
    else
        AppendLocked(text);
    bool wake = Pending.size() >= kWakeThreshold;
    mutexUnlock(&Lock);

    if (Immediate)
    {
        mutexLock(&WriteLock);
        mutexLock(&Lock);
        std::string chunk;
        chunk.swap(Pending);
        const size_t dropped = DroppedBytes;
        DroppedBytes = 0;
        mutexUnlock(&Lock);
        WriteOut(chunk, dropped);
        mutexUnlock(&WriteLock);
        return;
    }
    if (wake)
        condvarWakeOne(&Wake);
}

void LogSetImmediate(bool on)
{
    Immediate = on;
}

void LogPrint(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    LogPrintV(fmt, args);
    va_end(args);
}

}

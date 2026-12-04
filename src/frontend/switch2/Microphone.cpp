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

#include "Microphone.h"
#include "Log.h"
#include "Util.h"

#include <algorithm>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace Switch2
{

namespace
{

constexpr size_t kStackSize = 0x8000;
constexpr int kPriority = 0x2D; // below the main thread: four buffers (40 ms) of slack

// The core takes a sample every 704 cycles of the ARM7 bus clock (Mic.cpp).
constexpr double kCoreRate = 33513982.0 / 704.0;

// Waits of 100 ms without a buffer before the device is opened again (after
// the HOME menu, for example).
constexpr u32 kSilentWaits = 5;

u64 NowUS()
{
    return armTicksToNs(armGetSystemTick()) / 1000;
}

}

Microphone::Microphone()
{
    mutexInit(&Lock);
    condvarInit(&Wake);
}

void Microphone::Start()
{
    mutexLock(&Lock);
    ReadPos = WritePos = Count = 0; // nothing from an earlier use
    Active = true;
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
    if (ThreadUp)
        return;
    const int core = NextWorkerCore();
    const Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_FAILED(rc) || R_FAILED(threadStart(&Worker)))
    {
        LogPrint("mic: cannot start the thread (0x%x)\n", rc);
        if (R_SUCCEEDED(rc))
            threadClose(&Worker);
        Failed = true;
        return;
    }
    RegisterThread("mic", Worker.handle, core);
    ThreadUp = true;
}

void Microphone::Stop()
{
    mutexLock(&Lock);
    Active = false;
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
}

void Microphone::Shutdown()
{
    if (ThreadUp)
    {
        mutexLock(&Lock);
        Quit = true;
        Active = false;
        condvarWakeOne(&Wake);
        mutexUnlock(&Lock);
        threadWaitForExit(&Worker);
        UnregisterThread(Worker.handle);
        threadClose(&Worker);
        ThreadUp = false;
        Quit = false;
    }
    for (void*& m : Memory)
    {
        free(m);
        m = nullptr;
    }
}

int Microphone::Read(s16* data, int max)
{
    if (Count.load(std::memory_order_acquire) == 0)
    {
        if (Open)
            EmptyReads.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    mutexLock(&Lock);
    const u32 n = std::min<u32>(max > 0 ? max : 0, Count);
    for (u32 i = 0; i < n; i++)
    {
        data[i] = Ring[ReadPos];
        ReadPos = (ReadPos + 1) % kRing;
    }
    Count -= n;
    mutexUnlock(&Lock);
    return (int)n;
}

void Microphone::Skip(int count)
{
    mutexLock(&Lock);
    const u32 n = std::min<u32>(count > 0 ? count : 0, Count);
    ReadPos = (ReadPos + n) % kRing;
    Count -= n;
    Skipped += n;
    mutexUnlock(&Lock);
}

void Microphone::ThreadEntry(void* arg)
{
    static_cast<Microphone*>(arg)->Run();
}

void Microphone::Run()
{
    mutexLock(&Lock);
    while (!Quit)
    {
        if (!Active)
        {
            condvarWait(&Wake, &Lock);
            continue;
        }
        mutexUnlock(&Lock);
        const bool opened = Capture();
        mutexLock(&Lock);
        // Not again before the game opens the microphone again.
        while (!opened && Active && !Quit)
            condvarWait(&Wake, &Lock);
    }
    mutexUnlock(&Lock);
}

bool Microphone::Capture()
{
    const u64 openStart = NowUS();
    Result rc = audinInitialize(); // the default device
    if (R_FAILED(rc))
    {
        LogPrint("mic: the microphone did not open: rc 0x%x (module %u, description %u)\n", rc, R_MODULE(rc),
                 R_DESCRIPTION(rc));
        Failed = true;
        return false;
    }
    const u32 rate = audinGetSampleRate() ? audinGetSampleRate() : 48000;
    const u32 channels = std::clamp<u32>(audinGetChannelCount(), 1, 2);
    const u32 bytes = kBufferFrames * channels * sizeof(s16);
    const u32 size = (kBufferFrames * 2 * sizeof(s16) + 0xFFF) & ~0xFFFu; // room for two channels
    AudioInBuffer buffers[kBuffers] = {};
    for (int i = 0; i < kBuffers; i++)
    {
        if (!Memory[i])
            Memory[i] = aligned_alloc(0x1000, size);
        memset(Memory[i], 0, size);
        buffers[i].buffer = Memory[i];
        buffers[i].buffer_size = size;
        buffers[i].data_size = bytes;
        audinAppendAudioInBuffer(&buffers[i]);
    }
    rc = audinStartAudioIn();
    if (R_FAILED(rc))
    {
        LogPrint("mic: the microphone did not start: rc 0x%x\n", rc);
        audinExit();
        Failed = true;
        return false;
    }
    Pos = 0;
    Prev = 0;
    Open = true;
    const u64 start = NowUS();
    LogPrint("mic: open (%u Hz, %u channel(s)) in %.1f ms\n", rate, channels, (start - openStart) / 1000.0);

    u32 captured = 0, silentWaits = 0;
    s32 peak = 0;
    bool again = false;
    while (Active && !Quit)
    {
        AudioInBuffer* released = nullptr;
        u32 count = 0;
        rc = audinWaitCaptureFinish(&released, &count, 100000000ull);
        if (R_FAILED(rc))
        {
            if (rc == KERNELRESULT(TimedOut) && ++silentWaits < kSilentWaits)
                continue;
            LogPrint("mic: no buffer (rc 0x%x after %u waits): opening it again\n", rc, silentWaits);
            again = true;
            break;
        }
        silentWaits = 0;
        while (count > 0 && released)
        {
            const u32 frames = (u32)(released->data_size / (channels * sizeof(s16)));
            const s16* s = (const s16*)released->buffer;
            for (u32 i = 0; i < frames; i++)
                peak = std::max(peak, abs((s32)s[i * channels]));
            Push(s, frames, channels, rate);
            captured++;
            released->data_size = bytes;
            audinAppendAudioInBuffer(released);
            released = nullptr;
            count = 0;
            if (R_FAILED(audinGetReleasedAudioInBuffer(&released, &count)))
                break;
        }
    }
    audinStopAudioIn();
    audinExit();
    Open = false;

    mutexLock(&Lock);
    const u32 overflow = Overflow, emptyReads = EmptyReads.exchange(0), skipped = Skipped;
    Overflow = Skipped = 0;
    mutexUnlock(&Lock);
    // Dropped: the core did not read (the in-game menu); empty reads: the
    // core asked before the next buffer came (normal, many in fast-forward).
    LogPrint("mic: closed after %.1f s: %u buffers, peak %d, %u samples dropped (queue full), %u empty reads, %u "
             "skipped (blowing hotkey)\n",
             (NowUS() - start) / 1e6, captured, (int)peak, overflow, emptyReads, skipped);
    if (again)
        svcSleepThread(100000000ull); // not in a tight loop if it keeps failing
    return true;
}

void Microphone::Push(const s16* frames, u32 count, u32 channels, u32 rate)
{
    if (count == 0)
        return;
    double step = rate / kCoreRate;
    mutexLock(&Lock);
    // As the Qt frontend: a little more when the queue runs low, a little
    // less when it fills (the core reads at the emulated rate, which runs
    // at the Switch's display rate here).
    if (Count < kRing / 4)
        step *= 0.99;
    else if (Count > kRing * 3 / 4)
        step *= 1.01;
    // Linear interpolation over the previous buffer's last sample (at -1)
    // and this buffer.
    while (Pos < count - 1)
    {
        const int i = (int)floor(Pos);
        const double f = Pos - i;
        const s32 a = i < 0 ? Prev : frames[i * channels];
        const s32 b = frames[(i + 1) * channels];
        if (Count < kRing)
        {
            Ring[WritePos] = (s16)lrint(a + (b - a) * f);
            WritePos = (WritePos + 1) % kRing;
            Count++;
        }
        else
            Overflow++;
        Pos += step;
    }
    Pos -= count;
    Prev = frames[(count - 1) * channels];
    mutexUnlock(&Lock);
}

}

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

#include "Audio.h"

#include <algorithm>
#include <malloc.h>
#include <math.h>
#include <string.h>

#include "NDS.h"
#include "Platform.h"
#include "SPU.h"

#include "Emulator.h"
#include "UiSound.h"
#include "Util.h"

using namespace melonDS;
using melonDS::Platform::Log;
using melonDS::Platform::LogLevel;

namespace Switch2
{

// audout buffers must be 0x1000-aligned and a multiple of 0x1000 in size.
constexpr size_t kBufferAlign = 0x1000;

// The emulator gives up waiting after this long, so a stalled audio device
// cannot freeze it.
constexpr u64 kSyncTimeoutUS = 100'000;

// Buffers audout hands back within this time of each other are one burst.
constexpr u64 kBurstGapUS = 2'000;

constexpr int kAudioThreadPriority = 0x2B; // just above the emulation threads

// Regulate(): the PI loop, as in SW2PS2. The error is (target - level) /
// target. The level is smoothed by this much per frame, the integral moves by
// error * kIntegralGain per frame within +-kIntegralLimit, and the total
// adjustment stays within +-kAdjustLimit. The SPU's rate is set every
// kRateInterval frames. The steady correction measured on hardware is
// +0.00..+0.06%, so the integral needs far less room than SW2PS2's 0.4%.
// The integral only moves while vsync paces the frames (the previous swap
// waited longer than kSwapHeldUS) and the error is within kIntegralBand;
// larger errors are left to the proportional part, which is twice SW2PS2's
// so that it alone settles them (time constant target / (rate * gain), about
// 4 s for 1536 frames).
constexpr double kLevelSmoothing = 0.05;
constexpr double kProportionalGain = 0.008;
constexpr double kIntegralGain = 0.00002;
constexpr double kIntegralLimit = 0.0015;
constexpr double kAdjustLimit = 0.005;
constexpr int kRateInterval = 4;
constexpr u64 kSwapHeldUS = 1'000;
constexpr double kIntegralBand = 0.25;

// InsertSilence(): frames over which the last sample fades to silence.
constexpr int kFadeFrames = 256;

bool Audio::Init()
{
    mutexInit(&Lock);
    condvarInit(&Drained);

    Result rc = audoutInitialize();
    if (R_FAILED(rc))
    {
        Log(LogLevel::Error, "audoutInitialize failed (0x%x); no sound\n", rc);
        return false;
    }

    rc = audoutStartAudioOut();
    if (R_FAILED(rc))
    {
        Log(LogLevel::Error, "audoutStartAudioOut failed (0x%x); no sound\n", rc);
        audoutExit();
        return false;
    }

    Rate = audoutGetSampleRate();
    Log(LogLevel::Info, "audout: %u Hz, %u channels, format %d\n",
        audoutGetSampleRate(), audoutGetChannelCount(), (int)audoutGetPcmFormat());
    Log(LogLevel::Info, "audio: %d buffers of %d frames (%.1f ms each); ring of %d frames (%.1f ms)\n",
        kNumBuffers, kBufferFrames, kBufferFrames * 1000.0 / Rate, kRingFrames, kRingFrames * 1000.0 / Rate);
    Log(LogLevel::Info, "audio: smooth pacing keeps %d frames (%.1f ms) ahead of the speaker; the old pacing waits above %d frames (%.1f ms)\n",
        kPaceFrames, kPaceFrames * 1000.0 / Rate, kSyncFrames, kSyncFrames * 1000.0 / Rate);
    Log(LogLevel::Info, "audio: vsync pacing steers the queue to %d frames (%.1f ms), +-%.1f%% rate, waits above target + %d, refills below %d or when short twice in %d frames\n",
        TargetFrames(), TargetFrames() * 1000.0 / Rate, kAdjustLimit * 100, kCapMargin, kDryFrames, kShortWindow);

    // The same size as SPU::InitOutput picks: the power of two (at least 512)
    // that holds one 60 Hz frame of output, doubled.
    int spuFrames = 512;
    while (spuFrames < (int)ceil(Rate / 60.0))
        spuFrames <<= 1;
    spuFrames <<= 1;
    Log(LogLevel::Info, "audio: the SPU output buffer holds %d frames (%.1f ms); when full, it drops the oldest\n",
        spuFrames, spuFrames * 1000.0 / Rate);

    Ring = std::make_unique<s16[]>(kRingFrames * 2);

    const size_t bytes = kBufferFrames * 2 * sizeof(s16);
    const size_t size = (bytes + kBufferAlign - 1) & ~(kBufferAlign - 1);
    for (int i = 0; i < kNumBuffers; i++)
    {
        BufferMemory[i] = memalign(kBufferAlign, size);
        memset(BufferMemory[i], 0, size);

        Buffers[i].next = nullptr;
        Buffers[i].buffer = BufferMemory[i];
        Buffers[i].buffer_size = size;
        Buffers[i].data_size = bytes;
        Buffers[i].data_offset = 0;
        audoutAppendAudioOutBuffer(&Buffers[i]);
    }

    Running = true;
    int core = NextWorkerCore();
    rc = threadCreate(&AudioThread, ThreadEntry, this, nullptr, 0x10000, kAudioThreadPriority, core);
    if (R_FAILED(rc) || R_FAILED(threadStart(&AudioThread)))
    {
        Log(LogLevel::Error, "Could not start the audio thread (0x%x)\n", rc);
        Running = false;
        audoutStopAudioOut();
        audoutExit();
        return false;
    }
    Log(LogLevel::Info, "audio thread on core %d, priority 0x%x\n", core, kAudioThreadPriority);
    RegisterThread("audio", AudioThread.handle, core);

    Started = true;
    return true;
}

void Audio::Shutdown()
{
    if (!Started)
        return;

    // Each step logged: see the shutdown in main.cpp.
    Log(LogLevel::Info, "exit: audio: thread\n");
    Running = false;
    UnregisterThread(AudioThread.handle);
    threadWaitForExit(&AudioThread);
    threadClose(&AudioThread);

    Log(LogLevel::Info, "exit: audio: audoutStopAudioOut\n");
    audoutStopAudioOut();
    Log(LogLevel::Info, "exit: audio: audoutExit\n");
    audoutExit();

    for (int i = 0; i < kNumBuffers; i++)
    {
        free(BufferMemory[i]);
        BufferMemory[i] = nullptr;
    }
    Started = false;
}

void Audio::Attach(NDS* nds)
{
    mutexLock(&Lock);
    Source = nds;
    RingRead = 0;
    RingCount = 0;
    LevelSum = 0;
    LevelCount = 0;
    RanShort = false;
    mutexUnlock(&Lock);
    HaveLevel = false;
    Integral = 0;
    RateTicks = 0;
    ShortAgo = kShortWindow;
    condvarWakeAll(&Drained);
}

void Audio::Push()
{
    if (!Started)
        return;

    mutexLock(&Lock);
    if (Source)
    {
        // All the SPU has, into the free part of the ring, which may wrap
        // around its end. What does not fit stays in the SPU.
        while (RingCount < kRingFrames)
        {
            const int tail = (RingRead + RingCount) % kRingFrames;
            const int room = std::min(kRingFrames - RingCount, kRingFrames - tail);
            const int got = Source->SPU.ReadOutput(&Ring[tail * 2], room);
            if (got <= 0)
                break;
            RingCount += got;
            if (got < room)
                break;
        }

        if (RingCount == kRingFrames && Source->SPU.GetOutputSize() > 0)
            Stats.RingFull++;
    }
    RanShort = false;
    mutexUnlock(&Lock);
}

void Audio::PushTrimmed()
{
    if (!Started)
        return;

    mutexLock(&Lock);
    if (Source)
    {
        const int want = std::max(0, TargetFrames() - RingCount);
        int drop = Source->SPU.GetOutputSize() - want;
        s16 scratch[2 * 256];
        while (drop > 0)
        {
            const int got = Source->SPU.ReadOutput(scratch, std::min(drop, 256));
            if (got <= 0)
                break;
            drop -= got;
        }
    }
    mutexUnlock(&Lock);
    Push();
}

s64 Audio::FramesAhead(u64 now) const
{
    // What the current burst handed to the output, less what has played
    // since the audio thread last handed it a buffer.
    double out = 0;
    if (LastFinishUS && now > LastFinishUS)
        out = std::max(0.0, BurstFrames - (now - LastFinishUS) * Rate / 1'000'000.0);
    else if (LastFinishUS)
        out = BurstFrames;

    return RingCount + Source->SPU.GetOutputSize() + (s64)out;
}

void Audio::Pace()
{
    if (!Started)
        return;

    const u64 deadline = TimeUS() + kSyncTimeoutUS;
    bool waited = false;

    for (;;)
    {
        mutexLock(&Lock);
        if (!Source)
        {
            mutexUnlock(&Lock);
            break;
        }

        const u64 now = TimeUS();
        const s64 excess = FramesAhead(now) - kPaceFrames;
        if (excess < 0)
        {
            mutexUnlock(&Lock);
            break;
        }
        if (now >= deadline)
        {
            Stats.SyncTimeouts++;
            mutexUnlock(&Lock);
            break;
        }
        mutexUnlock(&Lock);

        // The estimate falls at the sample rate: sleep until it is below the
        // target, then look again.
        waited = true;
        u64 waitUS = (u64)((excess + 1) * 1'000'000.0 / Rate) + 1;
        waitUS = std::min(waitUS, deadline - now);
        svcSleepThread((s64)waitUS * 1000);
    }

    if (waited)
    {
        mutexLock(&Lock);
        Stats.SyncWaits++;
        mutexUnlock(&Lock);
    }
}

void Audio::SyncWait()
{
    WaitBelow(kSyncFrames);
}

void Audio::CapWait()
{
    if (WaitBelow(TargetFrames() + kCapMargin))
        CapWaited = true;
}

int Audio::Waiting()
{
    if (!Started)
        return 0;
    mutexLock(&Lock);
    const int waiting = Source ? RingCount + Source->SPU.GetOutputSize() : 0;
    mutexUnlock(&Lock);
    return waiting;
}

bool Audio::WaitBelow(int frames)
{
    if (!Started)
        return false;

    // The audio thread wakes us after each buffer it hands to audout.
    const u64 deadline = TimeUS() + kSyncTimeoutUS;
    bool waited = false;

    mutexLock(&Lock);
    while (Source && RingCount + Source->SPU.GetOutputSize() >= frames)
    {
        waited = true;
        u64 now = TimeUS();
        if (now >= deadline)
        {
            Stats.SyncTimeouts++;
            break;
        }
        condvarWaitTimeout(&Drained, &Lock, (deadline - now) * 1000);
    }
    if (waited)
        Stats.SyncWaits++;
    mutexUnlock(&Lock);
    return waited;
}

void Audio::Prime()
{
    if (!Started)
        return;
    mutexLock(&Lock);
    if (Source)
    {
        const int waiting = RingCount + Source->SPU.GetOutputSize();
        if (waiting < TargetFrames())
            InsertSilence(TargetFrames() - waiting);
    }
    mutexUnlock(&Lock);
}

void Audio::InsertSilence(int frames)
{
    // Fade from the last frame waiting (if any) so that the gap does not click.
    s16 left = 0, right = 0;
    if (RingCount > 0)
    {
        const int last = (RingRead + RingCount - 1) % kRingFrames;
        left = Ring[last * 2];
        right = Ring[last * 2 + 1];
    }

    frames = std::min(frames, kRingFrames - RingCount);
    for (int i = 0; i < frames; i++)
    {
        const int pos = (RingRead + RingCount) % kRingFrames;
        const int scale = i < kFadeFrames ? kFadeFrames - i : 0;
        Ring[pos * 2] = (s16)(left * scale / kFadeFrames);
        Ring[pos * 2 + 1] = (s16)(right * scale / kFadeFrames);
        RingCount++;
    }
}

void Audio::Regulate(u64 heldUS)
{
    if (!Started)
        return;

    const int target = TargetFrames();

    mutexLock(&Lock);
    if (!Source)
    {
        mutexUnlock(&Lock);
        return;
    }

    // What the audio thread saw since the last frame. It fills a buffer every
    // 10.7 ms or so, so there are one or two samples per frame (none in some).
    const u32 count = LevelCount;
    const double mean = count ? (double)LevelSum / count : 0.0;
    LevelSum = 0;
    LevelCount = 0;

    // Ran dry (see Audio.h), before this frame's sound is pushed: a little
    // silence now rather than one underrun after another while the slow rate
    // change catches up.
    const int waiting = RingCount + Source->SPU.GetOutputSize();
    const bool shortAgain = RanShort && ShortAgo < kShortWindow;
    ShortAgo = RanShort ? 0 : std::min(ShortAgo + 1, kShortWindow);
    const bool dry = waiting < kDryFrames || shortAgain;
    if (dry)
    {
        InsertSilence(target / 2);
        Stats.Prefills++;
    }

    if (dry)
    {
        LevelEma = RingCount + Source->SPU.GetOutputSize();
        HaveLevel = true;
    }
    else if (count)
    {
        if (!HaveLevel)
            LevelEma = mean;
        else
            LevelEma += (mean - LevelEma) * kLevelSmoothing;
        HaveLevel = true;
    }

    double adjust = 0;
    if (HaveLevel)
    {
        const double err = (target - LevelEma) / target;
        const double proportional = err * kProportionalGain;
        const double trial = std::clamp(Integral + err * kIntegralGain, -kIntegralLimit, kIntegralLimit);

        // Anti-windup: see Audio.h.
        const double total = proportional + trial;
        const bool saturated = (total > kAdjustLimit && err > 0) || (total < -kAdjustLimit && err < 0);
        const bool paced = heldUS > kSwapHeldUS;
        const bool hold = dry || CapWaited || !paced || std::fabs(err) > kIntegralBand || saturated;
        if (hold)
            Stats.HeldFrames++;
        else
            Integral = trial;

        adjust = std::clamp(proportional + Integral, -kAdjustLimit, kAdjustLimit);
    }
    CapWaited = false;

    // A positive adjustment makes more sound per frame: the SPU's samples are
    // taken as coming more slowly, so each makes more output frames.
    if (++RateTicks >= kRateInterval)
    {
        RateTicks = 0;
        Source->SPU.SetOutputSkew(kBaseOutputSkew / (1.0 + adjust));
    }

    if (Stats.RateFrames == 0 || adjust < Stats.AdjMin)
        Stats.AdjMin = adjust;
    if (Stats.RateFrames == 0 || adjust > Stats.AdjMax)
        Stats.AdjMax = adjust;
    Stats.AdjSum += adjust;
    Stats.RateFrames++;
    mutexUnlock(&Lock);
}

void Audio::ResetRate()
{
    mutexLock(&Lock);
    if (Source)
        Source->SPU.SetOutputSkew(kBaseOutputSkew);
    LevelSum = 0;
    LevelCount = 0;
    mutexUnlock(&Lock);
    HaveLevel = false;
    Integral = 0;
    RateTicks = 0;
    CapWaited = false;
}

void Audio::SetTarget(int index)
{
    TargetIdx = std::clamp(index, 0, kNumTargets - 1);
    Log(LogLevel::Info, "audio: queue target %d frames (%.1f ms)\n", TargetFrames(), TargetFrames() * 1000.0 / Rate);
}

AudioStats Audio::TakeStats()
{
    mutexLock(&Lock);
    AudioStats stats = Stats;
    Stats = AudioStats();
    stats.Target = TargetFrames();
    stats.Level = HaveLevel ? LevelEma : 0.0;
    mutexUnlock(&Lock);
    return stats;
}

void Audio::ThreadEntry(void* arg)
{
    static_cast<Audio*>(arg)->Run();
}

void Audio::Run()
{
    while (Running)
    {
        AudioOutBuffer* released = nullptr;
        u32 count = 0;
        Result rc = audoutWaitPlayFinish(&released, &count, 100'000'000ULL);
        if (R_FAILED(rc) || !released || count == 0)
            continue;

        Fill(released, TimeUS());
        audoutAppendAudioOutBuffer(released);
    }
}

void Audio::Fill(AudioOutBuffer* buffer, u64 now)
{
    s16* samples = static_cast<s16*>(buffer->buffer);
    int got = 0;

    mutexLock(&Lock);
    if (Source)
    {
        const int fill = RingCount + Source->SPU.GetOutputSize();

        // The older sound in the ring first, then what the SPU has made since
        // the last Push().
        const int fromRing = std::min(RingCount, kBufferFrames);
        const int first = std::min(fromRing, kRingFrames - RingRead);
        memcpy(samples, &Ring[RingRead * 2], first * 2 * sizeof(s16));
        memcpy(samples + first * 2, &Ring[0], (fromRing - first) * 2 * sizeof(s16));
        RingRead = (RingRead + fromRing) % kRingFrames;
        RingCount -= fromRing;
        got = fromRing;

        if (got < kBufferFrames)
        {
            const int more = Source->SPU.ReadOutput(samples + got * 2, kBufferFrames - got);
            if (more > 0)
                got += more;
        }

        if (Stats.Buffers == 0 || fill < Stats.FillMin)
            Stats.FillMin = fill;
        if (Stats.Buffers == 0 || fill > Stats.FillMax)
            Stats.FillMax = fill;
        Stats.FillSum += fill;
        Stats.Buffers++;
        LevelSum += fill;
        LevelCount++;

        if (got <= 0)
        {
            Stats.EmptyBuffers++;
        }
        else if (got < kBufferFrames)
        {
            Stats.Underruns++;
            Stats.PaddedFrames += kBufferFrames - got;
        }
        if (got < kBufferFrames)
            RanShort = true;

        if (LastFinishUS && now - LastFinishUS > Stats.LongestGapUS)
            Stats.LongestGapUS = now - LastFinishUS;
    }

    // The output side of Pace()'s estimate. A buffer that comes long after
    // the previous one starts a new burst: by then the last burst has played.
    if (!LastFinishUS || now - LastFinishUS >= kBurstGapUS)
        BurstFrames = 0;
    else
        BurstFrames = std::max(0.0, BurstFrames - (now - LastFinishUS) * Rate / 1'000'000.0);
    BurstFrames += kBufferFrames;
    LastFinishUS = now;

    mutexUnlock(&Lock);
    condvarWakeAll(&Drained);

    if (got <= 0)
    {
        memset(samples, 0, kBufferFrames * 2 * sizeof(s16));
    }
    else if (got < kBufferFrames)
    {
        // Underrun: hold the last frame rather than click to silence.
        const s16 left = samples[(got - 1) * 2];
        const s16 right = samples[(got - 1) * 2 + 1];
        for (int i = got; i < kBufferFrames; i++)
        {
            samples[i * 2] = left;
            samples[i * 2 + 1] = right;
        }
    }

    // The menus' click over it (UiSound.h), with or without a game.
    UiSound::Mix(samples, kBufferFrames, Rate);

    buffer->data_size = kBufferFrames * 2 * sizeof(s16);
}

}

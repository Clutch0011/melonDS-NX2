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

#include "Perf.h"

#include "Emulator.h"

#include <algorithm>
#include <stdint.h>
#include <stdio.h>

#include <switch.h>
#include <ouncevk/profile.h>

#include "Audio.h"
#include "Canvas.h"
#include "Log.h"
#include "Video.h"
#include "FlipProbe.h"
#include "FrameDelay.h"
#include "Util.h"

namespace Switch2
{

namespace
{

constexpr u64 kReportIntervalUS = 1'000'000;

// Frames at least this long are logged one by one (1.5 refreshes at 60 Hz),
// at most kMaxHitchLogs times per report.
constexpr u64 kHitchUS = 25'000;
constexpr u32 kMaxHitchLogs = 10;

constexpr u64 kSlowUS = 20'000;
constexpr u64 kVerySlowUS = 34'000;
constexpr u64 kBucketLimitsUS[] = {17'000, 20'000, 25'000, 34'000, 50'000};

// An eglSwapBuffers that takes longer than this waited for the display.
constexpr u64 kSwapBlockedUS = 2'000;

// TrackVsync: a swap longer than this was held by the display (one that does
// not wait takes 0.3-0.7 ms on hardware); a free run this long is logged when
// it ends.
constexpr u64 kSwapHeldUS = 1'000;
constexpr u32 kFreeRunLogFrames = 10;
constexpr double kRefreshUS = 1'000'000.0 / 60.0;

constexpr u32 kOverlayBackground = 0xA0000000; // translucent black
constexpr u32 kOverlayText = 0xFFFFFFFF;
constexpr u32 kOverlayTextDim = 0xFFC8C8C8;
constexpr int kOverlayPadding = 6, kOverlayPaddingY = 2;

double MS(u64 us)
{
    return us / 1000.0;
}

unsigned long long ULL(u64 v)
{
    return (unsigned long long)v;
}

const char* OperationModeName(int mode)
{
    switch (mode)
    {
    case AppletOperationMode_Handheld: return "handheld";
    case AppletOperationMode_Console: return "docked";
    default: return "unknown";
    }
}

const char* PerformanceModeName(int mode)
{
    switch (mode)
    {
    case ApmPerformanceMode_Normal: return "normal";
    case ApmPerformanceMode_Boost: return "boost";
    default: return "unknown";
    }
}

// Appends the non-empty buckets of an OunceVK timer histogram: bucket 0 is
// under 2 us, bucket i is from 2^i us.
int AppendHistogram(char* out, size_t size, const char* name, const ouncevk_profile_timer_stats& t)
{
    int pos = snprintf(out, size, " | %s us", name);
    for (int i = 0; i < OUNCEVK_PROFILE_BUCKETS && pos > 0 && (size_t)pos < size; i++)
    {
        if (!t.buckets[i])
            continue;
        if (i == 0)
            pos += snprintf(out + pos, size - pos, " <2:%u", t.buckets[i]);
        else
            pos += snprintf(out + pos, size - pos, " %u+:%u", 1u << i, t.buckets[i]);
    }
    return pos;
}

// CPU time a thread of this process has used, in system ticks.
bool ThreadTicks(Handle thread, u64& ticks)
{
    if (R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, thread, UINT64_MAX)))
        return true;
    return R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCountDeprecated, thread, UINT64_MAX));
}

void FormatPercent(char* out, size_t size, int percent)
{
    if (percent < 0)
        snprintf(out, size, "-");
    else
        snprintf(out, size, "%d%%", percent);
}

}

void PerfMonitor::StartWindow()
{
    Win = Window();
    WindowStart = TimeUS();
    WindowStartTick = armGetSystemTick();
    WindowWaitCount = MainThreadWaitCount();
}

void PerfMonitor::BeginSession(const std::string& name)
{
    Active = true;
    FrameNumber = 0;
    SessionStart = TimeUS();
    PausedAt = 0;
    SessionPausedUS = 0;
    SessionSlow = SessionVerySlow = SessionWorstUS = 0;
    SessionEmulate = SessionCpu = SessionRender2D = SessionWait3D = 0;
    LastOperationMode = LastPerformanceMode = -1;
    HaveReport = false;
    MainThreadPercent = CoreThreadPercent = -1;
    FreeRun = 0;

    // Start the GPU counters and the thread CPU times from here.
    ouncevk_profile profile;
    ouncevk_profile_read(&profile, true);
    for (ThreadInfo& t : RegisteredThreads())
        t.HaveLast = ThreadTicks(t.ThreadHandle, t.LastTicks);
    StartWindow();

    LogPrint("session: started %s (pacing: %s, frame queue: %s, swap interval %d, frame delay %s, cpu %u MHz%s, gpu %u MHz%s, jit %s, renderer %s)\n",
             name.c_str(), Pacing, Queue, Interval, Delay, ClockMHz, ClockMax ? " max" : "", GpuClockMHz,
             GpuClockMax ? " max" : "", JITOn ? "on" : "off", RendererName.c_str());
    LogModeIfChanged();
}

void PerfMonitor::Pause()
{
    if (Active && !PausedAt)
        PausedAt = TimeUS();
}

void PerfMonitor::Resume()
{
    if (!Active || !PausedAt)
        return;
    SessionPausedUS += TimeUS() - PausedAt;
    PausedAt = 0;
    // The next window starts now, without the menu's GPU work and CPU time.
    ouncevk_profile profile;
    ouncevk_profile_read(&profile, true);
    for (ThreadInfo& t : RegisteredThreads())
        t.HaveLast = ThreadTicks(t.ThreadHandle, t.LastTicks);
    StartWindow();
    FreeRun = 0;
}

void PerfMonitor::EndSession()
{
    if (!Active)
        return;
    if (PausedAt)
    {
        SessionPausedUS += TimeUS() - PausedAt;
        PausedAt = 0;
    }

    const double seconds = (TimeUS() - SessionStart - SessionPausedUS) / 1e6;
    const double frames = FrameNumber ? (double)FrameNumber : 1.0;
    LogPrint("session: ended after %llu frames in %.1f s (%.2f fps average, %.1f s in the menu left out) | >20ms %llu, >34ms %llu | worst frame %.2f ms"
             " | avg emu %.2f ms = cpu %.2f + %s %.2f + wait3d %.2f | renderer %s\n",
             ULL(FrameNumber), seconds, seconds > 0 ? FrameNumber / seconds : 0.0, SessionPausedUS / 1e6,
             ULL(SessionSlow), ULL(SessionVerySlow), MS(SessionWorstUS),
             MS(SessionEmulate) / frames, MS(SessionCpu) / frames,
             RenderLabel, MS(SessionRender2D) / frames, MS(SessionWait3D) / frames, RendererName.c_str());
    Active = false;
}

void PerfMonitor::SetJIT(bool on)
{
    JITOn = on;
}

void PerfMonitor::SetRenderer(const std::string& label, bool gl)
{
    RendererName = label;
    RenderLabel = gl ? "gl" : "2d";
}

void PerfMonitor::LogRenderer(const RendererStats& r)
{
    if (!Active || !r.GL)
        return;
    const double frames = r.Frames ? (double)r.Frames : 1.0;
    auto ms = [](u64 ticks) { return armTicksToNs(ticks) / 1e6; };
    const double ahead = r.CapturesAhead ? (double)r.CapturesAhead : 1.0;
    const double leadFrames = r.LeadFrames ? (double)r.LeadFrames : 1.0;
    LogPrint("gl: %s | %u frames | per frame: 2d %.2f ms, screen %.2f ms, 3d %.2f ms, capture read-back %.2f ms"
             " | %u read-backs, %.2f ms total, max %.2f ms, %u ahead (start %.3f, finish %.3f ms each) | early flush: %u flushes, %.3f ms each"
             " | emulation left after screen %.2f ms, after 3d %.2f ms\n",
             RendererName.c_str(), r.Frames, ms(r.Ticks2D) / frames, ms(r.TicksScreen) / frames,
             ms(r.Ticks3D) / frames, ms(r.TicksCapture) / frames, r.CaptureSyncs, ms(r.TicksCapture),
             ms(r.CaptureMaxTicks), r.CapturesAhead, ms(r.TicksCaptureStart) / ahead,
             ms(r.TicksCaptureFinish) / ahead, r.Flushes,
             r.Flushes ? ms(r.TicksFlush) / r.Flushes : 0.0, ms(r.LeadScreenTicks) / leadFrames,
             ms(r.Lead3DTicks) / leadFrames);
}

void PerfMonitor::LogJIT(const JITStats& jit)
{
    if (!Active || !jit.Available)
        return;
    LogPrint("jit: %s | %llu publishes, %llu KiB, %.2f ms total, avg %.1f max %llu us, %u failed\n",
             JITOn ? "on" : "off", ULL(jit.Publishes), ULL(jit.Bytes / 1024), jit.TotalUS / 1000.0,
             jit.Publishes ? (double)jit.TotalUS / jit.Publishes : 0.0, ULL(jit.MaxUS), jit.Failures);
}

void PerfMonitor::SetClock(u32 mhz, bool max)
{
    ClockMHz = mhz;
    ClockMax = max;
}

void PerfMonitor::SetGpuClock(u32 mhz, bool max)
{
    GpuClockMHz = mhz;
    GpuClockMax = max;
}

void PerfMonitor::SetPacing(const char* name)
{
    Pacing = name;
    if (Active)
        LogPrint("pacing: %s\n", name);
}

void PerfMonitor::SetPresent(const char* frameQueue, int swapInterval)
{
    Queue = frameQueue;
    Interval = swapInterval;
}

void PerfMonitor::SetDelay(const char* mode)
{
    Delay = mode;
}

void PerfMonitor::LogDelay(const DelayStats& d)
{
    if (!Active)
        return;

    if (d.Frames == 0)
    {
        LogPrint("delay: %s | not used (vsync rate pacing with the one frame queue only)\n", Delay);
        return;
    }

    char slept[160];
    if (d.Delayed)
        snprintf(slept, sizeof(slept), "slept in %u of %u frames, avg %.2f min %.2f max %.2f ms, over the target avg %.2f max %.2f ms",
                 d.Delayed, d.Frames, MS(d.SumUS) / d.Delayed, MS(d.MinUS), MS(d.MaxUS),
                 MS(d.OverSumUS) / d.Delayed, MS(d.OverMaxUS));
    else
        snprintf(slept, sizeof(slept), "slept in 0 of %u frames", d.Frames);

    LogPrint("delay: %s | %s | target now %.2f ms | GPU wait before it min %.2f ms, %u under %.1f ms, %u under 0.5 ms"
             " | %u loop periods over %.1f ms | %u swaps with fewer than %d slots held\n",
             Delay, slept, MS(d.TargetUS), MS(d.WaitMinUS), d.WaitUnderMargin, MS(FrameDelay::kMarginUS),
             d.WaitUnderHalfMS, d.LongPeriods, MS(FrameDelay::kRefreshUS + FrameDelay::kOverrunUS),
             d.HeldLow, d.HeldUsual);
}

void PerfMonitor::LogPresent(const PresentStats& p)
{
    if (!Active || p.Frames == 0)
        return;

    // Histograms "count:frames", only the counts that occurred.
    auto histogram = [](char* out, size_t size, const u32* counts) {
        int pos = 0;
        out[0] = 0;
        for (int i = 0; i <= PresentStats::kMaxCount && pos >= 0 && (size_t)pos < size; i++)
            if (counts[i])
                pos += snprintf(out + pos, size - pos, "%s%d:%u", pos ? " " : "", i, counts[i]);
    };

    char pending[96], slots[96];
    histogram(pending, sizeof(pending), p.Pending);
    histogram(slots, sizeof(slots), p.BusySlots);

    LogPrint("present: queue %s, interval %d | GPU frames pending at frame start %s | layer slots held after swap %s"
             " (slots seen held 0x%llx) | probe avg %.1f max %.1f us | %u long GPU waits (longest %.0f ms)\n",
             Queue, Interval, pending, p.Probes ? slots : "n/a", ULL(p.SlotsSeenBusy),
             p.Probes ? (double)p.ProbeUS / p.Probes : 0.0, (double)p.ProbeMaxUS, p.LongWaits,
             p.LongestWaitUS / 1000.0);
}

void PerfMonitor::LogLatency(const LatencyStats& l, int key)
{
    if (!Active || l.Polls == 0) // the probe thread is not running
        return;

    key = std::clamp(key, 0, LatencyStats::kKeys - 1);
    const char* name = LatencyKeyName(key);

    // Flips come up to a few frames after their frame: right after a switch,
    // some belong to the previous setting.
    u32 others = 0;
    for (int k = 0; k < LatencyStats::kKeys; k++)
        if (k != key)
            others += l.InputToFlip[k].Count;
    char other[64] = "";
    if (others)
        snprintf(other, sizeof(other), " (+%u frames of the previous setting)", others);

    const LatencyStats::Accum& a = l.InputToFlip[key];
    const LatencyStats::Accum& q = l.SwapToFlip[key];
    const LatencyStats::Accum& s = l.OnScreen[key];
    char flip[160], screen[128];
    if (a.Count)
        snprintf(flip, sizeof(flip), "input->flip avg %.2f min %.2f max %.2f ms over %u frames, of which after the swap %.2f ms",
                 a.SumUS / 1000.0 / a.Count, a.MinUS / 1000.0, a.MaxUS / 1000.0, a.Count, q.SumUS / 1000.0 / a.Count);
    else
        snprintf(flip, sizeof(flip), "input->flip: no frame measured");
    if (s.Count)
        snprintf(screen, sizeof(screen), "on screen avg %.2f min %.2f max %.2f ms, %u over 25 ms",
                 s.SumUS / 1000.0 / s.Count, s.MinUS / 1000.0, s.MaxUS / 1000.0, l.OnScreenLong[key]);
    else
        snprintf(screen, sizeof(screen), "on screen: n/a");

    const LatencyStats::Accum& g = l.GpuAfterFree[key];
    char gpu[112] = "";
    if (g.Count)
        snprintf(gpu, sizeof(gpu), " | GPU done after its slot came free avg %.2f min %.2f max %.2f ms",
                 g.SumUS / 1000.0 / g.Count, g.MinUS / 1000.0, g.MaxUS / 1000.0);

    LogPrint("latency: queue %s%s | %s | %s%s | %u slots unknown, %u late, %u releases missed, %u outliers, %u dropped"
             " | layer read every %.2f ms (max %.2f), read max %llu us\n",
             name, other, flip, screen, gpu, l.UnknownSlots, l.Late, l.Missed, l.Outliers, l.Dropped,
             l.GapSumUS / 1000.0 / std::max<u32>(1, l.Polls), l.GapMaxUS / 1000.0, ULL(l.CallMaxUS));
}

void PerfMonitor::LogLatencySession(const LatencySummary* perKey)
{
    if (!Active)
        return;

    char line[640];
    int pos = 0;
    line[0] = 0;
    for (int k = 0; k < LatencyStats::kKeys && pos >= 0 && (size_t)pos < sizeof(line); k++)
    {
        const LatencySummary& s = perKey[k];
        if (!s.Count)
            continue;
        pos += snprintf(line + pos, sizeof(line) - pos,
                        " | %s: median %.1f p95 %.1f avg %.2f min %.1f max %.1f ms (%u frames)",
                        LatencyKeyName(k), s.MedianMS, s.P95MS, s.AvgMS, s.MinMS, s.MaxMS, s.Count);
    }
    LogPrint("latency: session input->flip%s\n", pos > 0 ? line : " | no frame measured");
}

void PerfMonitor::AddFrame(const FrameTiming& t)
{
    if (!Active)
        return;

    FrameNumber++;
    const u64 cpu = t.Emulate > t.Render2D + t.Wait3D ? t.Emulate - t.Render2D - t.Wait3D : 0;
    const u64 parts = t.Emulate + t.Draw + t.Swap + t.GpuWait + t.Delay + t.Sync + t.Save;
    const u64 other = t.Total > parts ? t.Total - parts : 0;

    if (Win.Frames == 0 || t.Total < Win.TotalMin)
        Win.TotalMin = t.Total;
    Win.Frames++;
    Win.Total.Add(t.Total);
    Win.Emulate.Add(t.Emulate);
    Win.Cpu.Add(cpu);
    Win.Render2D.Add(t.Render2D);
    Win.Wait3D.Add(t.Wait3D);
    Win.Draw.Add(t.Draw);
    Win.Swap.Add(t.Swap);
    Win.GpuWait.Add(t.GpuWait);
    Win.Delay.Add(t.Delay);
    Win.Sync.Add(t.Sync);
    Win.Save.Add(t.Save);
    Win.Other.Add(other);
    if (t.Swap > kSwapBlockedUS)
        Win.SwapsBlocked++;
    TrackVsync(t);

    int bucket = 0;
    while (bucket < kNumBuckets - 1 && t.Total >= kBucketLimitsUS[bucket])
        bucket++;
    Win.Buckets[bucket]++;

    if (t.Total > kSlowUS)
        SessionSlow++;
    if (t.Total > kVerySlowUS)
        SessionVerySlow++;
    if (t.Total > SessionWorstUS)
        SessionWorstUS = t.Total;
    SessionEmulate += t.Emulate;
    SessionCpu += cpu;
    SessionRender2D += t.Render2D;
    SessionWait3D += t.Wait3D;

    if (t.Total >= kHitchUS)
    {
        if (Win.HitchesLogged < kMaxHitchLogs)
        {
            Win.HitchesLogged++;
            LogPrint("hitch: frame %llu took %.2f ms = emu %.2f (cpu %.2f %s %.2f wait3d %.2f)"
                     " + draw %.2f + swap %.2f + gpuwait %.2f + delay %.2f + sync %.2f + save %.2f + other %.2f\n",
                     ULL(FrameNumber), MS(t.Total), MS(t.Emulate), MS(cpu), RenderLabel, MS(t.Render2D), MS(t.Wait3D),
                     MS(t.Draw), MS(t.Swap), MS(t.GpuWait), MS(t.Delay), MS(t.Sync), MS(t.Save), MS(other));
        }
        else
        {
            Win.HitchesNotLogged++;
        }
    }
}

void PerfMonitor::TrackVsync(const FrameTiming& t)
{
    // With FrameQueue::OneFrame the display holds the loop in the GPU wait
    // rather than in the swap.
    const u64 held = t.Swap + t.GpuWait;
    if (held <= kSwapHeldUS)
    {
        if (FreeRun == 0)
        {
            FreeRunUS = 0;
            FreeRunLead = FreeRunLeadMax = 0;
        }
        FreeRun++;
        FreeRunUS += t.Total;
        FreeRunLead = std::max(0.0, FreeRunLead + 1.0 - t.Total / kRefreshUS);
        FreeRunLeadMax = std::max(FreeRunLeadMax, FreeRunLead);
        return;
    }

    if (FreeRun >= kFreeRunLogFrames)
    {
        const double seconds = FreeRunUS / 1e6;
        LogPrint("vsync: swaps wait again (%.2f ms) after %u frames that did not (%.2f s, %.2f fps)"
                 " | modelled queue lead %.1f frames (max %.1f) | audio waiting %d frames (%.1f ms)\n",
                 MS(held), FreeRun, seconds, seconds > 0 ? FreeRun / seconds : 0.0,
                 FreeRunLead, FreeRunLeadMax, t.AudioWaiting, t.AudioWaiting / 48.0);
    }
    FreeRun = 0;
}

bool PerfMonitor::ReportDue() const
{
    return Active && TimeUS() - WindowStart >= kReportIntervalUS;
}

void PerfMonitor::Report(const AudioStats& audio)
{
    if (!Active)
        return;

    const u64 now = TimeUS();
    const u32 n = Win.Frames;
    const double seconds = (now - WindowStart) / 1e6;
    const double fps = seconds > 0 ? n / seconds : 0.0;
    auto avg = [n](const Accum& a) { return n ? MS(a.Sum) / n : 0.0; };
    const u32* b = Win.Buckets;
    const u32 slow = b[2] + b[3] + b[4] + b[5];
    const u32 verySlow = b[4] + b[5];
    const u64 waits = MainThreadWaitCount() - WindowWaitCount;

    LogPrint("perf: %.2f fps (%u frames in %.3f s) | frame avg %.2f min %.2f max %.2f ms | >20ms %u, >34ms %u"
             " | <17:%u <20:%u <25:%u <34:%u <50:%u >=50:%u | swap>2ms %u | pacing: %s | queue: %s, interval %d"
             " | delay: %s | cpu %u MHz%s | gpu %u MHz%s | jit %s | renderer %s\n",
             fps, n, seconds, avg(Win.Total), MS(Win.TotalMin), MS(Win.Total.Max), slow, verySlow,
             b[0], b[1], b[2], b[3], b[4], b[5], Win.SwapsBlocked, Pacing, Queue, Interval, Delay,
             ClockMHz, ClockMax ? " (max)" : "", GpuClockMHz, GpuClockMax ? " (max)" : "", JITOn ? "on" : "off",
             RendererName.c_str());
    LogPrint("perf: avg/max ms: emu %.2f/%.2f (cpu %.2f/%.2f %s %.2f/%.2f wait3d %.2f/%.2f, %llu waits)"
             " | draw %.2f/%.2f swap %.2f/%.2f gpuwait %.2f/%.2f delay %.2f/%.2f sync %.2f/%.2f save %.2f/%.2f"
             " other %.2f/%.2f\n",
             avg(Win.Emulate), MS(Win.Emulate.Max), avg(Win.Cpu), MS(Win.Cpu.Max),
             RenderLabel, avg(Win.Render2D), MS(Win.Render2D.Max), avg(Win.Wait3D), MS(Win.Wait3D.Max), ULL(waits),
             avg(Win.Draw), MS(Win.Draw.Max), avg(Win.Swap), MS(Win.Swap.Max),
             avg(Win.GpuWait), MS(Win.GpuWait.Max), avg(Win.Delay), MS(Win.Delay.Max),
             avg(Win.Sync), MS(Win.Sync.Max), avg(Win.Save), MS(Win.Save.Max),
             avg(Win.Other), MS(Win.Other.Max));
    if (Win.HitchesNotLogged)
        LogPrint("perf: %u more frames of %.0f ms or more were not logged one by one\n",
                 Win.HitchesNotLogged, MS(kHitchUS));

    const double fillAvg = audio.Buffers ? (double)audio.FillSum / audio.Buffers : 0.0;
    LogPrint("audio: %u buffers, %u underruns (%u frames padded), %u empty | fill min %d avg %.0f max %d frames"
             " | longest gap %.2f ms | emu waited in %u frames, %u timeouts | ring full %u\n",
             audio.Buffers, audio.Underruns, audio.PaddedFrames, audio.EmptyBuffers,
             audio.FillMin, fillAvg, audio.FillMax, MS(audio.LongestGapUS),
             audio.SyncWaits, audio.SyncTimeouts, audio.RingFull);
    if (audio.RateFrames)
    {
        // Levels in frames at 48 kHz: 48 frames per ms.
        LogPrint("rate: target %d frames (%.1f ms), level %.0f (%.1f ms) | adjust avg %+.3f%% min %+.3f%% max %+.3f%%"
                 " over %u frames | %u prefills | integral held in %u frames\n",
                 audio.Target, audio.Target / 48.0, audio.Level, audio.Level / 48.0,
                 audio.AdjSum / audio.RateFrames * 100, audio.AdjMin * 100, audio.AdjMax * 100,
                 audio.RateFrames, audio.Prefills, audio.HeldFrames);
    }

    LogThreads();
    LogGPU();
    LogModeIfChanged();

    HaveReport = true;
    FPS = (float)fps;
    FrameAvgMS = (float)avg(Win.Total);
    FrameMaxMS = (float)MS(Win.Total.Max);
    EmuAvgMS = (float)avg(Win.Emulate);
    CpuAvgMS = (float)avg(Win.Cpu);
    Render2DAvgMS = (float)avg(Win.Render2D);
    Wait3DAvgMS = (float)avg(Win.Wait3D);
    SwapAvgMS = (float)avg(Win.Swap);
    GpuWaitAvgMS = (float)avg(Win.GpuWait);
    DelayAvgMS = (float)avg(Win.Delay);
    SyncAvgMS = (float)avg(Win.Sync);
    SyncMaxMS = (float)MS(Win.Sync.Max);
    SlowFrames = slow;
    Underruns = audio.Underruns + audio.EmptyBuffers;
    HaveRate = audio.RateFrames > 0;
    TargetMS = (float)(audio.Target / 48.0);
    LevelMS = (float)(audio.Level / 48.0);
    AdjustPercent = HaveRate ? (float)(audio.AdjSum / audio.RateFrames * 100) : 0.f;

    StartWindow();
}

void PerfMonitor::LogThreads()
{
    // Share of one core's time that each thread ran during this window.
    const u64 wall = armGetSystemTick() - WindowStartTick;
    char line[512];
    int pos = 0;
    MainThreadPercent = CoreThreadPercent = -1;

    for (ThreadInfo& t : RegisteredThreads())
    {
        if (pos < 0 || (size_t)pos >= sizeof(line))
            break;

        u64 ticks = 0;
        const bool ok = ThreadTicks(t.ThreadHandle, ticks);
        const char* sep = pos ? " | " : "";
        if (ok && t.HaveLast && wall > 0)
        {
            const double percent = 100.0 * (double)(ticks - t.LastTicks) / (double)wall;
            pos += snprintf(line + pos, sizeof(line) - pos, "%s%s(c%d) %.1f%%", sep, t.Name.c_str(), t.Core, percent);
            if (t.Name == "main")
                MainThreadPercent = (int)(percent + 0.5);
            else if (t.Name == "core" && CoreThreadPercent < 0)
                CoreThreadPercent = (int)(percent + 0.5);
        }
        else
        {
            pos += snprintf(line + pos, sizeof(line) - pos, "%s%s(c%d) n/a", sep, t.Name.c_str(), t.Core);
        }
        t.LastTicks = ticks;
        t.HaveLast = ok;
    }

    LogPrint("threads: %s\n", pos ? line : "none registered");
}

void PerfMonitor::LogGPU()
{
    ouncevk_profile p;
    if (!ouncevk_profile_read(&p, true))
        return;

    char timers[384];
    int pos = 0;
    for (int i = 0; i < OUNCEVK_PROFILE_TIMER_COUNT && pos >= 0 && (size_t)pos < sizeof(timers); i++)
    {
        const ouncevk_profile_timer_stats& t = p.timers[i];
        pos += snprintf(timers + pos, sizeof(timers) - pos, " | %s %llux avg %.2f max %.2f ms",
                        ouncevk_profile_timer_name((ouncevk_profile_timer)i), ULL(t.count),
                        t.count ? MS(t.total_us) / t.count : 0.0, MS(t.max_us));
    }
    LogPrint("gpu: %llu execs (%llu KiB), %llu flushes, %llu signals, %llu syncs, peak %u in flight%s\n",
             ULL(p.execs), ULL(p.exec_bytes / 1024), ULL(p.flushes), ULL(p.signals), ULL(p.syncs),
             p.peak_inflight_submissions, timers);

    // Distribution of the two timers that can hold up a frame on screen.
    char hist[512];
    pos = AppendHistogram(hist, sizeof(hist), "acquire", p.timers[OUNCEVK_PROFILE_ACQUIRE]);
    if (pos > 0 && (size_t)pos < sizeof(hist))
        AppendHistogram(hist + pos, sizeof(hist) - pos, "present", p.timers[OUNCEVK_PROFILE_PRESENT]);
    LogPrint("gpu: histograms%s\n", hist);
}

void PerfMonitor::LogModeIfChanged()
{
    const int operation = (int)appletGetOperationMode();
    const int performance = (int)appletGetPerformanceMode();
    if (operation == LastOperationMode && performance == LastPerformanceMode)
        return;

    LogPrint("mode: %s, performance mode %s\n", OperationModeName(operation), PerformanceModeName(performance));
    LastOperationMode = operation;
    LastPerformanceMode = performance;
}

void PerfMonitor::DrawOverlay(Canvas& canvas, bool details, int maxWidth, int maxHeight) const
{
    // Each line by its parts, which stay whole where a line is broken.
    std::vector<std::vector<std::string>> lines;
    auto add = [&](const char* format, auto... values) {
        char text[128];
        snprintf(text, sizeof(text), format, values...);
        lines.back().push_back(text);
    };
    auto line = [&]() { lines.emplace_back(); };
    auto addPacing = [&]() { add("%s / %s%s / delay %s", Pacing, Queue, Interval == 1 ? "" : "  int0", Delay); };
    auto addRenderer = [&]() {
        if (JITOn)
            add("%s", "jit");
        if (RenderLabel[0] == 'g')
            add("%s", RendererName.c_str());
    };
    // Where there is little height, shorter parts, and at the end what
    // matters least: the names of settings.
    const bool tight = maxHeight >= 0;

    line();
    if (!HaveReport)
        add("%s", "measuring...");
    else
    {
        add("%.1f FPS", FPS);
        add(details && !tight ? " frame %.1f ms" : "%.1f ms", FrameAvgMS);
        add("max %.1f", FrameMaxMS);
    }
    if (HaveReport && details)
    {
        line();
        if (tight)
        {
            add("emu %.1f = cpu %.1f", EmuAvgMS, CpuAvgMS);
            add("+ %s %.1f", RenderLabel, Render2DAvgMS);
            add("+ 3d wait %.1f", Wait3DAvgMS);
        }
        else
            add("emu %.1f = cpu %.1f + %s %.1f + 3d wait %.1f", EmuAvgMS, CpuAvgMS, RenderLabel, Render2DAvgMS,
                Wait3DAvgMS);
        line();
        add("swap %.1f", SwapAvgMS);
        add("gpu %.1f", GpuWaitAvgMS);
        add("delay %.1f", DelayAvgMS);
        add("sync %.1f/%.1f", SyncAvgMS, SyncMaxMS);
        add("slow %u", SlowFrames);
        add("underrun %u", Underruns);
        line();
        char use[16];
        FormatPercent(use, sizeof(use), MainThreadPercent);
        add("main %s", use);
        FormatPercent(use, sizeof(use), CoreThreadPercent);
        add("core %s", use);
        if (!tight)
            addPacing();
        add("cpu %u%s", ClockMHz, ClockMax ? " max" : "");
        add("gpu %u%s", GpuClockMHz, GpuClockMax ? " max" : "");
        if (!tight)
            addRenderer();
        if (!PowerText.empty()) // once measured
        {
            line();
            for (size_t at = 0, end; at < PowerText.size(); at = end + 2)
            {
                end = std::min(PowerText.find("  ", at), PowerText.size());
                add("%s", PowerText.substr(at, end - at).c_str());
            }
        }
        if (HaveRate) // only in the vsync pacing
        {
            line();
            add("queue %.1f / %.0f ms", LevelMS, TargetMS);
            add("rate %+.2f%%", AdjustPercent);
        }
        if (tight)
        {
            line();
            addRenderer();
            addPacing();
        }
    }

    struct Span
    {
        std::string Text;
        u32 Color;
    };
    const char* const gap = "  ";
    const int gapW = Canvas::TextWidth(gap);
    const int textMax = maxWidth > 0 ? maxWidth - 2 * kOverlayPadding : INT32_MAX;
    const int maxRows = maxHeight < 0 ? INT32_MAX
                                      : std::max(1, (maxHeight - 2 * kOverlayPaddingY) / Canvas::kLineHeight);
    std::vector<std::vector<Span>> rows;
    int width;
    auto arrange = [&](bool together) {
        rows.clear();
        width = 0;
        int rowW = 0;
        for (size_t i = 0; i < lines.size(); i++)
        {
            const u32 color = i == 0 ? kOverlayText : kOverlayTextDim;
            bool newRow = !together || i == 0;
            for (const std::string& part : lines[i])
            {
                const int w = Canvas::TextWidth(part.c_str());
                if (newRow || rowW + gapW + w > textMax)
                {
                    rows.emplace_back();
                    rows.back().push_back({part, color});
                    rowW = w;
                }
                else
                {
                    rows.back().push_back({gap + part, color});
                    rowW += gapW + w;
                }
                newRow = false;
                if ((int)rows.size() <= maxRows)
                    width = std::max(width, rowW);
            }
        }
    };
    arrange(false);
    if ((int)rows.size() > maxRows)
        arrange(true);
    if ((int)rows.size() > maxRows)
        rows.resize(maxRows);

    // Fit the box to the text, in steps of 32 pixels so that the texture is
    // not reallocated for every small change.
    width = (width + 2 * kOverlayPadding + 31) & ~31;
    if (maxWidth > 0)
        width = std::min(width, maxWidth);
    canvas.Resize(width, (int)rows.size() * Canvas::kLineHeight + 2 * kOverlayPaddingY);

    canvas.Clear(kOverlayBackground);
    for (size_t i = 0; i < rows.size(); i++)
    {
        int x = kOverlayPadding;
        for (const Span& span : rows[i])
            x += canvas.DrawText(x, kOverlayPaddingY + (int)i * Canvas::kLineHeight, span.Text.c_str(), span.Color);
    }
}

}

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

#include "FlipProbe.h"

#include <algorithm>
#include <string.h>

#include <switch.h>

#include "Log.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// It sleeps nearly all the time and must wake on time; on its core it is
// above the log and save writers, which wait on the SD card.
constexpr int kThreadPriority = 0x2A;
constexpr size_t kStackSize = 0x8000;
constexpr u64 kPollNS = 1'000'000;  // a layer read costs about 13 us
constexpr u64 kIdleNS = 20'000'000; // between games
constexpr u64 kOutlierUS = 1'000'000;
constexpr u64 kLongOnScreenUS = 25'000;

u64 TicksToUS(u64 ticks)
{
    return armTicksToNs(ticks) / 1000;
}

}

void LatencyStats::Accum::Add(u64 us)
{
    if (Count == 0 || us < MinUS)
        MinUS = us;
    if (us > MaxUS)
        MaxUS = us;
    SumUS += us;
    Count++;
}

bool FlipProbe::Start(void* layer)
{
    if (Started)
        return true;

    Layer = layer;
    ResetState();
    ReadFailed = false;
    Quit = false;

    const int core = BackgroundCore();
    Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kThreadPriority, core);
    if (R_SUCCEEDED(rc))
    {
        rc = threadStart(&Worker);
        if (R_FAILED(rc))
            threadClose(&Worker);
    }
    if (R_FAILED(rc))
    {
        LogPrint("latency: cannot start the flip probe thread (0x%x); no latency measurement\n", rc);
        return false;
    }

    Started = true;
    RegisterThread("flip", Worker.handle, core);
    LogPrint("latency: flip probe thread on core %d, priority 0x%x, reads the layer every %.1f ms\n",
             core, kThreadPriority, kPollNS / 1e6);
    return true;
}

void FlipProbe::Stop()
{
    if (!Started)
        return;

    Quit = true;
    UnregisterThread(Worker.handle);
    threadWaitForExit(&Worker);
    threadClose(&Worker);
    Started = false;
}

void FlipProbe::SetActive(bool active, bool keepSession)
{
    if (active)
    {
        // A new epoch: the thread forgets the frames and slots of before.
        Epoch.fetch_add(1, std::memory_order_acq_rel);
        mutexLock(&Lock);
        Stats = LatencyStats();
        if (!keepSession)
        {
            memset(Hist, 0, sizeof(Hist));
            for (auto& s : Session)
                s = LatencyStats::Accum();
        }
        mutexUnlock(&Lock);
        DroppedRecords = 0;
    }
    Active.store(active, std::memory_order_release);
}

void FlipProbe::AddFrame(u64 inputTick, u64 swapTick, u64 gpuDoneTick, int slot, int key)
{
    const u64 index = NextIndex++;
    if (!Started || !Active.load(std::memory_order_relaxed))
        return;

    const u32 head = Head.load(std::memory_order_relaxed);
    if (head - Tail.load(std::memory_order_acquire) >= kRing)
    {
        DroppedRecords.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    Record& r = Ring[head % kRing];
    r.Epoch = Epoch.load(std::memory_order_relaxed);
    r.Index = index;
    r.InputTick = inputTick;
    r.SwapTick = swapTick;
    r.GpuDoneTick = gpuDoneTick;
    r.Slot = (slot >= 0 && slot < kSlots) ? (s8)slot : (s8)-1;
    r.Key = (u8)std::clamp(key, 0, LatencyStats::kKeys - 1);
    Head.store(head + 1, std::memory_order_release);
}

LatencyStats FlipProbe::TakeStats()
{
    mutexLock(&Lock);
    LatencyStats out = Stats;
    Stats = LatencyStats();
    mutexUnlock(&Lock);
    out.Dropped = DroppedRecords.exchange(0, std::memory_order_relaxed);
    return out;
}

void FlipProbe::TakeSession(LatencySummary out[LatencyStats::kKeys])
{
    // The value at fraction q of the sorted latencies, from the histogram
    // (the middle of its bin).
    auto percentile = [](const u32* hist, u32 count, double q) {
        const u64 rank = std::max<u64>(1, (u64)(q * count + 0.999999));
        u64 seen = 0;
        for (int b = 0; b <= kBins; b++)
        {
            seen += hist[b];
            if (seen >= rank)
                return b == kBins ? (double)kHistMS : (b + 0.5) / kBinsPerMS;
        }
        return (double)kHistMS;
    };

    mutexLock(&Lock);
    for (int k = 0; k < LatencyStats::kKeys; k++)
    {
        const LatencyStats::Accum& a = Session[k];
        LatencySummary s;
        s.Count = a.Count;
        if (a.Count)
        {
            s.AvgMS = a.SumUS / 1000.0 / a.Count;
            s.MinMS = a.MinUS / 1000.0;
            s.MaxMS = a.MaxUS / 1000.0;
            s.MedianMS = percentile(Hist[k], a.Count, 0.5);
            s.P95MS = percentile(Hist[k], a.Count, 0.95);
        }
        out[k] = s;
        Session[k] = LatencyStats::Accum();
        memset(Hist[k], 0, sizeof(Hist[k]));
    }
    mutexUnlock(&Lock);
}

void FlipProbe::ThreadEntry(void* arg)
{
    static_cast<FlipProbe*>(arg)->Run();
}

void FlipProbe::Run()
{
    u32 epoch = Epoch.load(std::memory_order_acquire) - 1; // start afresh at the first game
    const u64 period = armNsToTicks(kPollNS);
    u64 next = armGetSystemTick();

    while (!Quit.load(std::memory_order_acquire))
    {
        if (!Active.load(std::memory_order_acquire) || ReadFailed)
        {
            // Throw away what came in meanwhile.
            Tail.store(Head.load(std::memory_order_acquire), std::memory_order_release);
            HavePrev = false;
            svcSleepThread(kIdleNS);
            next = armGetSystemTick();
            continue;
        }

        const u32 e = Epoch.load(std::memory_order_acquire);
        if (e != epoch)
        {
            ResetState();
            epoch = e;
        }

        const u64 t0 = armGetSystemTick();
        u64 freeSlots = 0;
        const Result rc = vi2GetLayerAvailability(static_cast<Vi2Layer*>(Layer), &freeSlots);
        const u64 t1 = armGetSystemTick();
        if (R_FAILED(rc))
        {
            LogPrint("latency: vi2GetLayerAvailability failed (0x%x); no latency measurement\n", rc);
            ReadFailed = true;
            continue;
        }
        const u64 sample = t0 + (t1 - t0) / 2;

        mutexLock(&Lock);
        Stats.Polls++;
        Stats.CallMaxUS = std::max(Stats.CallMaxUS, TicksToUS(t1 - t0));
        if (HavePrev)
        {
            const u64 gap = TicksToUS(sample - PrevTick);
            Stats.GapSumUS += gap;
            Stats.GapMaxUS = std::max(Stats.GapMaxUS, gap);
        }
        mutexUnlock(&Lock);

        const u64 free = freeSlots & kSlotMask;
        if (HavePrev)
        {
            // A slot that came free did so between the two reads: take the middle.
            const u64 released = free & ~PrevFree;
            const u64 when = PrevTick + (sample - PrevTick) / 2;
            for (int s = 0; s < kSlots; s++)
                if (released & (1ULL << s))
                    Released(s, when);
        }
        PrevFree = free;
        PrevTick = sample;
        HavePrev = true;

        // Then the frames presented since. A released slot's owner came at
        // least a frame earlier, so it is known already; taking the new ones
        // first could hand a slot released just now to the frame presented
        // in it right after this read.
        TakeRecords(epoch);

        next += period;
        const u64 now = armGetSystemTick();
        if (next > now)
            svcSleepThread(armTicksToNs(next - now));
        else
            next = now; // behind (the thread was held up): no burst of reads to catch up
    }
}

void FlipProbe::ResetState()
{
    for (auto& f : Recent)
        f = Frame();
    for (auto& owner : SlotOwner)
        owner = kNoFrame;
    for (auto& t : SlotFreeTick)
        t = 0;
    HavePrev = false;
}

void FlipProbe::TakeRecords(u32 epoch)
{
    u32 tail = Tail.load(std::memory_order_relaxed);
    const u32 head = Head.load(std::memory_order_acquire);
    while (tail != head)
    {
        const Record r = Ring[tail % kRing];
        tail++;
        if (r.Epoch == epoch)
            TakeRecord(r);
    }
    Tail.store(tail, std::memory_order_release);
}

void FlipProbe::TakeRecord(const Record& r)
{
    Frame& f = Recent[r.Index % kRecent];
    if (f.Index == r.Index && f.Shown && !f.HaveRecord)
    {
        // Its flip was seen before its record came (it came during its swap).
        f.HaveRecord = true;
        f.InputTick = r.InputTick;
        f.SwapTick = r.SwapTick;
        f.Key = r.Key;
        mutexLock(&Lock);
        AddLatency(f.Key, f.ShownTick - f.InputTick, f.ShownTick > f.SwapTick ? f.ShownTick - f.SwapTick : 0);
        mutexUnlock(&Lock);
    }
    else
    {
        f = Frame();
        f.Index = r.Index;
        f.HaveRecord = true;
        f.InputTick = r.InputTick;
        f.SwapTick = r.SwapTick;
        f.Key = r.Key;
    }

    if (r.Slot < 0)
        return;

    mutexLock(&Lock);
    if (HavePrev && (PrevFree & (1ULL << r.Slot)))
    {
        // Free again already: its release went by before its owner was
        // known (a shallow queue); leave it unowned rather than hand the
        // slot's next release to this frame.
        Stats.Late++;
    }
    else
    {
        if (SlotOwner[r.Slot] != kNoFrame)
            Stats.Missed++; // released and presented again between two reads
        SlotOwner[r.Slot] = r.Index;

        // The slot came free before this frame was presented in it.
        const u64 freeTick = SlotFreeTick[r.Slot];
        if (r.GpuDoneTick && freeTick && r.GpuDoneTick > freeTick)
        {
            const u64 us = TicksToUS(r.GpuDoneTick - freeTick);
            if (us <= kOutlierUS)
                Stats.GpuAfterFree[r.Key].Add(us);
        }
    }
    mutexUnlock(&Lock);
}

void FlipProbe::Released(int slot, u64 tick)
{
    SlotFreeTick[slot] = tick;
    const u64 owner = SlotOwner[slot];
    SlotOwner[slot] = kNoFrame;
    if (owner == kNoFrame)
        return; // presented before this game, or its frame was not known

    mutexLock(&Lock);

    // The frame in the slot left the screen.
    const Frame* f = Find(owner);
    if (f && f->Shown && f->HaveRecord && tick > f->ShownTick)
    {
        const u64 us = TicksToUS(tick - f->ShownTick);
        if (us > kOutlierUS)
            Stats.Outliers++;
        else
        {
            Stats.OnScreen[f->Key].Add(us);
            if (us > kLongOnScreenUS)
                Stats.OnScreenLong[f->Key]++;
        }
    }

    // The next frame took its place.
    Frame& g = Recent[(owner + 1) % kRecent];
    if (g.Index == owner + 1)
    {
        if (!g.Shown)
        {
            g.Shown = true;
            g.ShownTick = tick;
            if (g.HaveRecord && tick > g.InputTick)
                AddLatency(g.Key, tick - g.InputTick, tick > g.SwapTick ? tick - g.SwapTick : 0);
        }
    }
    else
    {
        // Its record has not come yet; TakeRecord finishes it.
        g = Frame();
        g.Index = owner + 1;
        g.Shown = true;
        g.ShownTick = tick;
    }

    mutexUnlock(&Lock);
}

FlipProbe::Frame* FlipProbe::Find(u64 index)
{
    Frame& f = Recent[index % kRecent];
    return f.Index == index ? &f : nullptr;
}

void FlipProbe::AddLatency(int key, u64 inputToFlip, u64 swapToFlip)
{
    const u64 us = TicksToUS(inputToFlip);
    if (us > kOutlierUS)
    {
        Stats.Outliers++;
        return;
    }
    Stats.InputToFlip[key].Add(us);
    Stats.SwapToFlip[key].Add(TicksToUS(swapToFlip));
    Session[key].Add(us);
    Hist[key][std::min<u64>(us * kBinsPerMS / 1000, kBins)]++;
}

}

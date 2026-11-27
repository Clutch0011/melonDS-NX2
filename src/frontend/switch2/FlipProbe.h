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

#ifndef SWITCH2_FLIPPROBE_H
#define SWITCH2_FLIPPROBE_H

#include <atomic>

#include <switch.h>

namespace Switch2
{

// Latency measurements since the last FlipProbe::TakeStats(), kept apart
// per setting: the frame queue (Video's FrameQueue), without and with the
// frame delay (Video::LatencyKey).
struct LatencyStats
{
    static constexpr int kKeys = 4; // one frame, driver, the same with the frame delay

    struct Accum
    {
        u32 Count = 0;
        u64 SumUS = 0, MinUS = 0, MaxUS = 0;
        void Add(u64 us);
    };

    // From reading a frame's input to the flip that put it on screen, and
    // the part of that after its eglSwapBuffers returned.
    Accum InputToFlip[kKeys];
    Accum SwapToFlip[kKeys];
    // How long each frame stayed on screen (from its flip to the next), and
    // how many stayed over 25 ms (the next frame missed its refresh).
    Accum OnScreen[kKeys];
    u32 OnScreenLong[kKeys] = {};
    // From the moment a frame's slot came free (before the frame was
    // presented in it) to the moment the GPU had drawn the frame, where the
    // main thread knows the latter (one frame). The GPU draws into a
    // slot only once the display has really stopped reading it: about 0.5 ms
    // means a slot comes free at the flip, about a refresh more means VI2
    // announces it a refresh before the flip (then the real flips are that
    // much later than the input->flip times above).
    Accum GpuAfterFree[kKeys];

    u32 UnknownSlots = 0; // frames whose slot the probes around the swap could not tell (counted by Video)
    u32 Missed = 0;       // a slot was presented again before its release was seen
    u32 Late = 0;         // a frame's slot had come free again before its record came
    u32 Outliers = 0;     // over 1 s (the HOME menu), left out
    u32 Dropped = 0;      // frames the probe thread did not take in time

    // The probe thread's reads of the layer: how many, the time between two
    // (half of it is the uncertainty of each flip time) and the longest read.
    u32 Polls = 0;
    u64 GapSumUS = 0, GapMaxUS = 0, CallMaxUS = 0;
};

// Input-to-flip latency of one setting over a session.
struct LatencySummary
{
    u32 Count = 0;
    double AvgMS = 0, MedianMS = 0, P95MS = 0, MinMS = 0, MaxMS = 0;
};

// Input-to-flip latency of single frames. The display layer (VI2) holds the
// image slot of each presented frame until a newer frame replaces it on
// screen; then it sets the slot's bit in its availability mask again. A
// thread reads that mask about once a millisecond: the moment a frame's slot
// comes free is the flip that put the next frame on screen. The main thread
// tells which slot each frame was presented in (Video compares the mask
// right before and right after eglSwapBuffers) and when its input was read.
// Valid with swap interval 1, where the display shows every frame in turn.
class FlipProbe
{
public:
    // Starts the thread that reads the layer (a Vi2Layer*). Main thread.
    bool Start(void* layer);
    // Stops and joins the thread. Safe to call when it never started.
    void Stop();
    bool Running() const { return Started; }

    // On during a game; between games the thread only sleeps. Turning it on
    // starts afresh: a new session, or with keepSession (after the in-game
    // menu) only the frames and slots of before are forgotten. Main thread.
    void SetActive(bool active, bool keepSession = false);

    // Main thread, once per presented emulator frame (at the next frame's
    // swap): when its input was read, when its eglSwapBuffers returned and
    // when the GPU had drawn it (system ticks, 0 if not known), the slot it
    // was presented in (-1 if not known) and its setting (see LatencyStats).
    void AddFrame(u64 inputTick, u64 swapTick, u64 gpuDoneTick, int slot, int key);

    LatencyStats TakeStats();

    // Input-to-flip latency over the session (since SetActive(true)), per setting.
    void TakeSession(LatencySummary out[LatencyStats::kKeys]);

private:
    static constexpr int kSlots = 8; // the swapchain's images use the low slots
    static constexpr u64 kSlotMask = (1ULL << kSlots) - 1;
    static constexpr u64 kNoFrame = ~0ULL;

    struct Record
    {
        u32 Epoch;
        u64 Index;
        u64 InputTick, SwapTick, GpuDoneTick;
        s8 Slot;
        u8 Key;
    };

    // Recent frames on the probe thread, by index.
    struct Frame
    {
        u64 Index = kNoFrame;
        bool HaveRecord = false;
        bool Shown = false;
        u64 InputTick = 0, SwapTick = 0, ShownTick = 0;
        u8 Key = 0;
    };

    static void ThreadEntry(void* arg);
    void Run();
    void ResetState();
    void TakeRecords(u32 epoch);
    void TakeRecord(const Record& r);
    void Released(int slot, u64 tick);
    Frame* Find(u64 index);
    // Adds a latency (ticks) of a frame of setting `key`; with the lock held.
    void AddLatency(int key, u64 inputToFlip, u64 swapToFlip);

    ::Thread Worker = {};
    bool Started = false;
    void* Layer = nullptr;
    std::atomic<bool> Quit {false};
    std::atomic<bool> Active {false};
    std::atomic<u32> Epoch {0};

    // Main thread -> probe thread, single producer and single consumer.
    static constexpr u32 kRing = 64;
    Record Ring[kRing] = {};
    std::atomic<u32> Head {0}, Tail {0};
    u64 NextIndex = 0;              // main thread
    std::atomic<u32> DroppedRecords {0};

    // Probe thread only.
    static constexpr int kRecent = 32;
    Frame Recent[kRecent];
    u64 SlotOwner[kSlots];
    u64 SlotFreeTick[kSlots]; // when each slot last came free, 0 if not seen
    u64 PrevFree = 0, PrevTick = 0;
    bool HavePrev = false;
    bool ReadFailed = false;

    // Shared, under Lock.
    ::Mutex Lock = {};
    LatencyStats Stats;
    static constexpr int kBinsPerMS = 2;
    static constexpr int kHistMS = 250;
    static constexpr int kBins = kHistMS * kBinsPerMS;
    u32 Hist[LatencyStats::kKeys][kBins + 1] = {}; // the last bin: kHistMS and more
    LatencyStats::Accum Session[LatencyStats::kKeys];
};

}

#endif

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

#ifndef SWITCH2_AUDIO_H
#define SWITCH2_AUDIO_H

#include <memory>

#include <switch.h>

namespace melonDS { class NDS; }

namespace Switch2
{

// What the audio path did since the last Audio::TakeStats().
struct AudioStats
{
    u32 Buffers = 0;       // buffers handed to audout
    u32 Underruns = 0;     // buffers the console's sound could fill only in part
    u32 PaddedFrames = 0;  // frames repeated to fill those buffers
    u32 EmptyBuffers = 0;  // buffers there was no sound for at all
    int FillMin = 0;       // frames waiting (ring + SPU) when a buffer was filled
    int FillMax = 0;
    u64 FillSum = 0;       // FillSum / Buffers is the average
    u64 LongestGapUS = 0;  // longest time between two finished buffers
    u32 SyncWaits = 0;     // frames for which the emulator waited for audio
    u32 SyncTimeouts = 0;  // waits that gave up after the timeout
    u32 RingFull = 0;      // frames whose sound did not all fit in the ring

    // Rate control (Audio::Regulate, the vsync pacing).
    u32 RateFrames = 0;    // frames it ran for
    double AdjSum = 0;     // SPU output rate adjustment, as a fraction (+ = more sound)
    double AdjMin = 0;
    double AdjMax = 0;
    u32 Prefills = 0;      // times the queue ran dry and was refilled with silence
    u32 HeldFrames = 0;    // frames the integral did not move (see Regulate)
    int Target = 0;        // queue level it steers to, in frames (at TakeStats)
    double Level = 0;      // smoothed queue level, in frames (at TakeStats)
};

// Streams the console's sound to audout from a thread of its own, and paces
// the emulator by the audio clock.
//
// After each frame, Push() moves the frame's sound from the SPU's output
// buffer (2048 frames) into a larger ring. The audio thread fills audout
// buffers from the ring, then from the SPU (the frame that is running).
//
// audout hands buffers back on a 10 ms backend tick (10.7 ms buffers come
// back 10 ms apart, with a 20 ms gap every 15), and its played-sample counter
// only counts finished buffers, so the amount of sound waiting jumps.
// Pace() waits on
// an estimate of the sound ahead of the speaker instead: what is waiting,
// plus what the current burst handed to the output less what has played
// since, at the sample rate. That falls smoothly, so frames come at even
// intervals. SyncWait() is the earlier pacing, which waits for the bursts
// themselves; it is kept for comparison (ZL + Y).
//
// The default pacing does not wait on the audio clock at all: vsync paces
// the frames, and Regulate() keeps the sound in step by adjusting the SPU's
// output rate (by at most 0.5%, which cannot be heard as pitch). The queue
// level it steers is ring + SPU, sampled by the audio thread each time it
// fills a buffer (what is in audout is about the same at all times, as the
// thread hands buffers back at once), averaged and smoothed. A PI loop moves
// that level to the target. CapWait() only waits when the queue grows far
// past the target (when vsync does not hold frames back, as for a second or
// two after starting); a dry queue is refilled with a little silence.
//
// Dry: hardly any sound is left before Push(), or the audio thread ran short
// of sound in two frames close together. The second is what a scene the CPU
// cannot keep up with looks like: the frame's sound is there by the time
// Regulate() looks, but it came too late (log-iron1: 53 fps, 30 underruns a
// second for 10 s and no refill). A single stall is left alone: the display
// queue ran empty too, so the next frames come faster and bring the level
// back by themselves; silence on top would only push it towards CapWait().
//
// The integral only learns the steady difference between the screen and the
// audio clock (measured: under 0.1%). It holds still while something else
// moves the level: a CapWait() wait, a refill, a frame vsync did not pace
// (the CPU could not keep up, or the present queue, about 4 frames deep, was
// filling up again), an error over 25% (left to the proportional part), or
// an adjustment already at its limit. Otherwise it winds up there and
// overshoots for tens of seconds afterwards (Logs 7 and 8).
class Audio
{
public:
    static constexpr int kNumBuffers = 4;
    static constexpr int kBufferFrames = 512; // stereo s16 frames per buffer
    static constexpr int kRingFrames = 8192;  // between the SPU and audout
    static constexpr int kPaceFrames = 1536;  // Pace(): frames kept ahead of the speaker
    static constexpr int kSyncFrames = 1024;  // SyncWait(): frames waiting before the emulator waits

    // Regulate(): the queue levels it can steer to (ZL + Up / Down), in frames.
    static constexpr int kNumTargets = 4;
    static constexpr int kTargets[kNumTargets] = {1024, 1536, 2048, 2560};
    static constexpr int kDefaultTarget = 1;
    static constexpr int kCapMargin = 1600; // CapWait() waits above target + this
    static constexpr int kDryFrames = 200;  // a queue below this before Push() is refilled
    static constexpr int kShortWindow = 30; // so is one that ran short twice within this many video frames

    bool Init();
    void Shutdown();

    // The output rate; pass it to the core as NDSArgs::OutputSampleRate.
    double SampleRate() const { return Rate; }

    // Sets the console to play, or nullptr for silence, and empties the ring.
    // After Attach(nullptr) returns, the audio thread no longer touches the
    // old console.
    void Attach(melonDS::NDS* nds);

    // Main thread, after each frame: moves the frame's sound into the ring.
    void Push();
    // Push during fast-forward: the SPU then makes sound faster than it
    // plays, so only the newest is kept, as much as brings the queue to its
    // target; the rest is dropped (the sound skips but keeps its pitch).
    void PushTrimmed();

    // Main thread, once per frame: waits for the audio clock (see above).
    void Pace();
    void SyncWait();

    // Main thread, once per frame in the vsync pacing, after the frame ran and
    // before Push(): adjusts the SPU's output rate (see above).
    // heldUS is how long the display held the loop since the last frame ran:
    // the previous frame's eglSwapBuffers and this frame's GPU wait (a long
    // hold means vsync paces the frames).
    void Regulate(u64 heldUS);
    // Main thread, after the frame is shown, in the vsync pacing.
    void CapWait();

    // Frames waiting right now (ring + SPU), for the logs.
    int Waiting();
    // Puts the SPU's output rate back to the base and clears the controller,
    // when the pacing changes or a game starts.
    void ResetRate();
    // Fills the queue with silence up to the target, when the game goes on
    // after the in-game menu (Attach emptied it): the first frames, often
    // slow ones (the JIT compiles again after a state loads), then do not
    // run it dry, and the level starts where the controller wants it.
    void Prime();

    // The queue level Regulate() steers to: one of kTargets.
    void SetTarget(int index);
    int TargetIndex() const { return TargetIdx; }
    int TargetFrames() const { return kTargets[TargetIdx]; }

    // Returns the statistics and starts counting again.
    AudioStats TakeStats();

private:
    static void ThreadEntry(void* arg);
    void Run();
    void Fill(AudioOutBuffer* buffer, u64 now);
    s64 FramesAhead(u64 now) const; // with Lock held
    bool WaitBelow(int frames); // true if it waited
    void InsertSilence(int frames); // with Lock held, into the ring's tail

    bool Started = false;
    volatile bool Running = false;
    double Rate = 48000.0;
    ::Thread AudioThread;

    ::Mutex Lock;
    ::CondVar Drained;
    melonDS::NDS* Source = nullptr; // guarded by Lock
    AudioStats Stats;               // guarded by Lock

    // Sound frames (left, right) waiting for the audio thread, guarded by Lock.
    std::unique_ptr<s16[]> Ring;
    int RingRead = 0;  // first frame
    int RingCount = 0; // frames waiting

    // The audio thread had less than a buffer of sound since the last Push();
    // guarded by Lock.
    bool RanShort = false;

    // The output side of Pace()'s estimate, guarded by Lock: when the audio
    // thread last handed a buffer to audout, and how many frames the burst
    // it belongs to has handed over.
    u64 LastFinishUS = 0;
    double BurstFrames = 0;

    // Queue levels the audio thread saw since the last Regulate(), guarded by
    // Lock, and the controller's state (main thread).
    u64 LevelSum = 0;
    u32 LevelCount = 0;
    int TargetIdx = kDefaultTarget;
    bool HaveLevel = false;
    double LevelEma = 0;
    double Integral = 0;
    int RateTicks = 0;
    int ShortAgo = kShortWindow; // frames since Regulate() saw RanShort, up to kShortWindow
    bool CapWaited = false; // CapWait() waited since the last Regulate()

    AudioOutBuffer Buffers[kNumBuffers];
    void* BufferMemory[kNumBuffers] = {};
};

}

#endif

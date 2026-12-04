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

#ifndef SWITCH2_MICROPHONE_H
#define SWITCH2_MICROPHONE_H

#include <atomic>

#include <switch.h>

namespace Switch2
{

// The Switch's microphone for the DS's (docs/SWITCH2-MIC.md), as the Qt
// frontend's external microphone: the default audio input (audin; on the
// Switch 2 the built-in microphone, "BuiltInHeadset"), open while the game
// uses the DS's microphone. A thread of its own opens it, captures 10 ms
// buffers, takes one channel (both are the same) and resamples it to the
// rate the core reads at, into a ring that Read empties; the ring's level
// nudges the rate, as in the Qt frontend. Opening and closing happen on
// that thread, so the core's Mic_Start and Mic_Stop do not wait for them.
class Microphone
{
public:
    Microphone();
    ~Microphone() { Shutdown(); }

    // The game opened the DS's microphone / closed it.
    void Start();
    void Stop();
    // The thread gone and the device closed (the game ends).
    void Shutdown();

    // Up to max samples, at the core's rate (main thread). 0 while none
    // are queued, as the Qt frontend: the core keeps its last sample.
    int Read(s16* data, int max);
    // Throws away up to count queued samples (the blowing hotkey is held).
    void Skip(int count);
    // Whether the device is open and delivering.
    bool Capturing() const { return Open; }
    // True once after the device did not open.
    bool TakeFailure() { return Failed.exchange(false); }

private:
    static void ThreadEntry(void* arg);
    void Run();
    // One open to close; false when it did not open.
    bool Capture();
    // A buffer of frames: the first channel, resampled into the ring.
    void Push(const s16* frames, u32 count, u32 channels, u32 rate);

    static constexpr u32 kRing = 4096; // as the Qt frontend's
    static constexpr int kBuffers = 4;
    static constexpr u32 kBufferFrames = 480; // 10 ms at 48 kHz

    Thread Worker = {};
    bool ThreadUp = false;
    Mutex Lock;    // the ring, Active and Quit
    CondVar Wake;  // Active or Quit changed
    std::atomic<bool> Active {false};
    std::atomic<bool> Quit {false};
    std::atomic<bool> Open {false};
    std::atomic<bool> Failed {false};

    s16 Ring[kRing] = {};
    u32 ReadPos = 0, WritePos = 0;
    // Changed under Lock; read without it to see an empty ring, which the
    // core asks about at each of its samples while its own buffer is low
    // (27000 times a second on average in the first test on hardware).
    std::atomic<u32> Count {0};
    // The resampler, between buffers (capture thread only).
    double Pos = 0;
    s16 Prev = 0;
    // For the log line of each capture (under Lock).
    u32 Overflow = 0, Skipped = 0;
    std::atomic<u32> EmptyReads {0};

    void* Memory[kBuffers] = {};
};

}

#endif

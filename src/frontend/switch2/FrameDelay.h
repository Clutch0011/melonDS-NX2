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

#ifndef SWITCH2_FRAMEDELAY_H
#define SWITCH2_FRAMEDELAY_H

#include <switch/types.h>

namespace Switch2
{

// Whether the loop reads the input later in the frame. Switched in game with
// ZL + Left.
enum class DelayMode
{
    Off,
    Auto, // as late as the frames leave room for, learnt from the GPU wait
    Count,
};
const char* DelayModeName(DelayMode mode);

// What the frame delay saw and did since the last FrameDelay::TakeStats(),
// over the frames where it applies (see FrameDelay::Wait).
struct DelayStats
{
    u32 Frames = 0;
    u32 Delayed = 0;                     // frames it slept in
    u64 SumUS = 0, MinUS = 0, MaxUS = 0; // the time slept, over those frames
    u64 OverSumUS = 0, OverMaxUS = 0;    // slept longer than asked
    u64 TargetUS = 0;                    // the delay at the end of the window

    // The GPU wait before each delay: the room the previous frame left.
    u64 WaitMinUS = 0;
    u32 WaitUnderMargin = 0; // under FrameDelay::kMarginUS
    u32 WaitUnderHalfMS = 0; // under 0.5 ms
    // Frames whose swap found the display holding fewer slots than usual
    // (the most held in the last kHeldWindow to 2 * kHeldWindow frames).
    u32 HeldLow = 0;
    int HeldUsual = -1; // that usual count at the end of the window
    // Loop periods longer than a refresh by over FrameDelay::kOverrunUS:
    // frames that came later than the display.
    u32 LongPeriods = 0;
};

// Sleeps between Video::WaitPrevious and reading the input, so that the input
// is newer when the frame reaches the screen.
//
// With the one frame queue the loop waits each frame for the GPU to finish
// the previous frame; the GPU draws a frame only once the display gives back
// an image slot, so that wait ends at the same point of every refresh, and
// what the frame does not need of the refresh is spent in it (about 7 ms in
// light scenes, Log 13). Reading the input up to that much later still makes
// the frame's GPU work come before the slot it waits for, so the frame
// reaches the screen at the same flip with newer input. A frame that takes
// longer delays the next ones a little; the two frames queued in the display
// absorb that, but frames that keep taking longer than a refresh would make
// the display show frames twice.
//
// Auto keeps the GPU wait at kMarginUS or more on nearly all frames: it adds
// kStepUpUS to the delay after each frame that left that much and takes
// kStepDownUS off after each that did not. The delay settles where about
// kStepUpUS / (kStepUpUS + kStepDownUS), 4%, of the frames leave less than
// the margin. A frame that came too late may still show a GPU wait (the
// flush and the GPU's own work after the swap) so two more signs count as
// too late: a loop period over a refresh + kOverrunUS, and a swap that found
// the display holding fewer slots than usual (Video::HeldBeforeSwap: the
// frame came after the refresh that freed its slot, so one fewer frame was
// queued). A host model fitted to Log 13 keeps 0 repeated frames with these
// even when that GPU wait is above the margin.
class FrameDelay
{
public:
    static constexpr u64 kMarginUS = 2'000;
    static constexpr u64 kStepUpUS = 40;
    static constexpr u64 kStepDownUS = 1'000;
    static constexpr u64 kMaxUS = 10'000;
    static constexpr u64 kRefreshUS = 16'667; // 60 Hz
    static constexpr u64 kOverrunUS = 1'500;
    static constexpr u32 kHeldWindow = 60;

    void SetMode(DelayMode mode);
    DelayMode GetMode() const { return Mode; }

    // Starts again from no delay. Call when a game starts.
    void Reset();

    // Main thread, in game, right after Video::WaitPrevious and before the
    // input is read. gpuWaitUS is what WaitPrevious returned; applies says
    // whether the delay is used now (the vsync pacing with the one frame
    // queue, where that wait is the room left). heldBeforeSwap is
    // Video::HeldBeforeSwap() of the previous frame. Sleeps for the delay and
    // returns the time slept, in microseconds.
    u64 Wait(u64 gpuWaitUS, int heldBeforeSwap, bool applies);

    DelayStats TakeStats();

private:
    DelayMode Mode = DelayMode::Auto;
    u64 TargetUS = 0;
    u64 LastStartUS = 0; // the previous Wait, 0 if none since Reset
    // The most slots held before a swap in this window of kHeldWindow
    // frames and in the one before (-1: none yet).
    int HeldMax = -1, HeldMaxBefore = -1;
    u32 HeldFrames = 0;
    DelayStats Stats;
};

}

#endif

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

#include "FrameDelay.h"

#include <algorithm>

#include <switch.h>

#include "Log.h"
#include "Util.h"

namespace Switch2
{

const char* DelayModeName(DelayMode mode)
{
    switch (mode)
    {
    case DelayMode::Off: return "off";
    case DelayMode::Auto: return "auto";
    default: return "?";
    }
}

void FrameDelay::SetMode(DelayMode mode)
{
    Mode = mode;
    TargetUS = 0;
    LogPrint("frame delay: %s\n", DelayModeName(mode));
}

void FrameDelay::Reset()
{
    TargetUS = 0;
    LastStartUS = 0;
    HeldMax = HeldMaxBefore = -1;
    HeldFrames = 0;
    Stats = DelayStats();
}

u64 FrameDelay::Wait(u64 gpuWaitUS, int heldBeforeSwap, bool applies)
{
    const u64 start = TimeUS();
    const u64 period = LastStartUS ? start - LastStartUS : 0;
    LastStartUS = start;

    if (!applies)
    {
        // Start afresh when it applies again.
        TargetUS = 0;
        HeldMax = HeldMaxBefore = -1;
        HeldFrames = 0;
        return 0;
    }

    const bool longPeriod = period > kRefreshUS + kOverrunUS;

    // The usual count is the most seen lately, so that it follows a change
    // of the queue (after the driver queue, after a slow stretch).
    const int heldUsual = std::max(HeldMax, HeldMaxBefore);
    const bool heldLow = heldBeforeSwap >= 0 && heldUsual >= 0 && heldBeforeSwap < heldUsual;
    if (heldBeforeSwap >= 0)
        HeldMax = std::max(HeldMax, heldBeforeSwap);
    if (++HeldFrames >= kHeldWindow)
    {
        HeldMaxBefore = HeldMax;
        HeldMax = -1;
        HeldFrames = 0;
    }
    if (heldLow)
        Stats.HeldLow++;
    Stats.HeldUsual = std::max(HeldMax, HeldMaxBefore);

    if (Stats.Frames == 0 || gpuWaitUS < Stats.WaitMinUS)
        Stats.WaitMinUS = gpuWaitUS;
    Stats.Frames++;
    if (gpuWaitUS < kMarginUS)
        Stats.WaitUnderMargin++;
    if (gpuWaitUS < 500)
        Stats.WaitUnderHalfMS++;
    if (longPeriod)
        Stats.LongPeriods++;

    if (Mode != DelayMode::Auto)
    {
        TargetUS = 0;
        Stats.TargetUS = 0;
        return 0;
    }

    if (gpuWaitUS < kMarginUS || longPeriod || heldLow)
        TargetUS = TargetUS > kStepDownUS ? TargetUS - kStepDownUS : 0;
    else
        TargetUS = std::min(TargetUS + kStepUpUS, kMaxUS);
    Stats.TargetUS = TargetUS;
    if (TargetUS == 0)
        return 0;

    svcSleepThread((s64)TargetUS * 1000);
    const u64 slept = TimeUS() - start;
    const u64 over = slept > TargetUS ? slept - TargetUS : 0;

    if (Stats.Delayed == 0 || slept < Stats.MinUS)
        Stats.MinUS = slept;
    Stats.MaxUS = std::max(Stats.MaxUS, slept);
    Stats.SumUS += slept;
    Stats.OverSumUS += over;
    Stats.OverMaxUS = std::max(Stats.OverMaxUS, over);
    Stats.Delayed++;
    return slept;
}

DelayStats FrameDelay::TakeStats()
{
    DelayStats out = Stats;
    Stats = DelayStats();
    Stats.TargetUS = TargetUS;
    return out;
}

}

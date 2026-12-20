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

#include "TouchScroll.h"

#include <algorithm>
#include <math.h>

#include "Util.h"

namespace Switch2
{

namespace
{

constexpr float kDragThreshold = 12;

// The numbers of Android's ViewConfiguration, VelocityTracker and
// OverScroller. Its dp are 1/160 inch; the Switch 2's screen is 7.9 inches
// across, 1280 logical pixels wide.
constexpr float kPixelsPerInch = 186;
constexpr float kMinSpeed = 50 * kPixelsPerInch / 160; // pixels/s
constexpr float kMaxSpeed = 8000 * kPixelsPerInch / 160;
constexpr u64 kSpeedTimeUS = 100000; // the finger's speed is that of its last 0.1 s
constexpr u64 kRestTimeUS = 40000;   // a finger still for so long has none
constexpr float kFriction = 0.015f;
constexpr float kDeceleration = kFriction * 9.80665f * 39.37f * kPixelsPerInch * 0.84f;
constexpr float kInflexion = 0.35f;
const float kRate = logf(0.78f) / logf(0.9f);

// How far a glide is at a part of its time, both 0 to 1: the curve between
// (0, 0) and (1, 1) that OverScroller has in a table.
float GlideCurve(float time)
{
    if (time <= 0 || time >= 1)
        return time <= 0 ? 0 : 1;
    constexpr float kStartTension = 0.5f, kEndTension = 1;
    constexpr float p1 = kStartTension * kInflexion, p2 = 1 - kEndTension * (1 - kInflexion);
    float low = 0, high = 1, x = 0.5f;
    for (int i = 0; i < 20; i++)
    {
        x = (low + high) / 2;
        (3 * x * (1 - x) * ((1 - x) * p1 + x * p2) + x * x * x > time ? high : low) = x;
    }
    return 3 * x * (1 - x) * ((1 - x) * kStartTension + x * kEndTension) + x * x * x;
}

}

bool TouchScroll::Update(bool touching, float x, float y, const Area& list, float* scroll, float* target, float max)
{
    // A finger from before a turn has its start in the other shape.
    if (Ignored)
    {
        Ignored = WasDown = touching;
        Dragging = false;
        return false;
    }

    bool tap = false;
    const bool inList = list.W > 0 && scroll && target;
    if (touching && !WasDown)
    {
        StartX = x;
        StartY = LastY = y;
        // A touch on a list that glides holds it, and is no tap.
        Dragging = Gliding && inList && list.Contains(x, y);
        Gliding = false;
        NumSamples = 0;
        AddSample(y);
    }
    else if (touching)
    {
        AddSample(y);
        if (inList && list.Contains(StartX, StartY))
        {
            if (fabsf(y - StartY) > kDragThreshold)
                Dragging = true;
            if (Dragging)
                *scroll = *target = std::clamp(*scroll - (y - LastY), 0.f, max);
        }
        LastY = y;
    }
    else if (WasDown)
    {
        tap = !Dragging;
        if (Dragging && inList)
            Glide(*scroll, -Speed(), max);
        Dragging = false;
    }
    WasDown = touching;
    return tap;
}

void TouchScroll::AddSample(float y)
{
    // A finger at rest adds none, as on Android, where it sends no events.
    if (NumSamples && Samples[NumSamples - 1].Y == y)
        return;
    const u64 now = TimeUS();
    if (NumSamples && now - Samples[NumSamples - 1].Time > kRestTimeUS)
        NumSamples = 0;
    if (NumSamples == kSamples)
    {
        std::copy(Samples + 1, Samples + kSamples, Samples);
        NumSamples--;
    }
    Samples[NumSamples++] = {now, y};
}

float TouchScroll::Speed() const
{
    if (NumSamples < 2)
        return 0;
    const Sample& last = Samples[NumSamples - 1];
    if (TimeUS() - last.Time > kRestTimeUS)
        return 0;

    // The parabola nearest to the samples (least squares), and its slope at
    // the last one. Times in s before it, places from it.
    double n = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, y0 = 0, y1 = 0, y2 = 0;
    for (int i = 0; i < NumSamples; i++)
    {
        const u64 age = last.Time - Samples[i].Time;
        if (age > kSpeedTimeUS)
            continue;
        const double t = -(double)age / 1e6, y = Samples[i].Y - last.Y;
        n++;
        t1 += t;
        t2 += t * t;
        t3 += t * t * t;
        t4 += t * t * t * t;
        y0 += y;
        y1 += y * t;
        y2 += y * t * t;
    }
    const double s11 = t2 - t1 * t1 / n, s12 = t3 - t1 * t2 / n, s22 = t4 - t2 * t2 / n;
    const double r1 = y1 - t1 * y0 / n, r2 = y2 - t2 * y0 / n;
    if (s11 <= 0)
        return 0;
    double slope = r1 / s11; // of a line, for two samples
    if (n >= 3)
    {
        const double det = s11 * s22 - s12 * s12;
        if (det > 0)
            slope = (r1 * s22 - r2 * s12) / det;
    }
    return std::clamp((float)slope, -kMaxSpeed, kMaxSpeed);
}

void TouchScroll::Glide(float from, float speed, float max)
{
    if (fabsf(speed) < kMinSpeed)
        return;
    const float l = logf(kInflexion * fabsf(speed) / kDeceleration);
    const float by = kDeceleration * expf(kRate / (kRate - 1) * l);
    // It ends on a whole pixel of the screen, which has 3 for 2 of these.
    const float to = 2 * roundf((from + copysignf(by, speed)) / 2);
    Gliding = true;
    GlideStart = TimeUS();
    GlideTime = expf(l / (kRate - 1));
    GlideFrom = from;
    GlideBy = to - from;
}

void TouchScroll::Step(float& scroll, float& target, float max)
{
    if (!Gliding)
    {
        Approach(scroll, target);
        return;
    }
    const float part = (TimeUS() - GlideStart) / 1e6f / GlideTime;
    const float at = GlideFrom + GlideBy * GlideCurve(part);
    scroll = target = std::clamp(at, 0.f, max);
    if (part >= 1 || at != scroll)
        Gliding = false;
}

void TouchScroll::Approach(float& scroll, float target)
{
    const float d = target - scroll;
    scroll = fabsf(d) < 0.5f ? target : scroll + d * 0.35f;
}

void TouchScroll::Interrupt()
{
    Ignored = WasDown;
    Gliding = false;
}

void TouchScroll::IgnoreTouch()
{
    Ignored = true;
    Gliding = false;
}

}

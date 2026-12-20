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

#ifndef SWITCH2_TOUCHSCROLL_H
#define SWITCH2_TOUCHSCROLL_H

#include <switch/types.h>

namespace Switch2
{

// The finger on a menu with a list: a tap, or a drag that moves the list. A
// list let go of while it moves glides on and slows down as on Android, and
// stops at its ends, at the next touch and at a button.
//
// Positions are logical pixels. A list's position is the menu's own, as two
// numbers: where it is, and the target it comes to by itself after a button.
class TouchScroll
{
public:
    struct Area
    {
        float X, Y, W, H;
        bool Contains(float x, float y) const { return x >= X && x < X + W && y >= Y && y < Y + H; }
    };

    // The touch of one frame. list: where a drag has to begin to move the
    // list, empty if there is none now; max: the list's last position.
    // Returns whether it was a tap: a finger lifted that moved no list. It
    // counts where it began, StartX and StartY.
    bool Update(bool touching, float x, float y, const Area& list = {}, float* scroll = nullptr,
                float* target = nullptr, float max = 0);
    float StartX = 0, StartY = 0;

    // Once for every frame drawn: the list glides on, or else comes nearer to
    // its target.
    void Step(float& scroll, float& target, float max);
    static void Approach(float& scroll, float target);

    // The list stays where it is: for a button, or a new target.
    void Stop() { Gliding = false; }
    bool IsGliding() const { return Gliding; }

    // When the screen has another shape, or shows something else: a finger
    // that is down does nothing more until it is lifted.
    void Interrupt();
    // The same where this did not see the touches before.
    void IgnoreTouch();
    // No finger, no glide.
    void Reset() { *this = TouchScroll(); }

private:
    void AddSample(float y);
    float Speed() const; // of the finger when it is lifted, down the screen
    void Glide(float from, float speed, float max);

    bool WasDown = false;
    bool Ignored = false;
    bool Dragging = false;
    float LastY = 0;

    // Where the finger was lately.
    static constexpr int kSamples = 16;
    struct Sample
    {
        u64 Time; // us
        float Y;
    };
    Sample Samples[kSamples] = {};
    int NumSamples = 0; // the last is the newest

    bool Gliding = false;
    u64 GlideStart = 0; // us
    float GlideTime = 0; // s
    float GlideFrom = 0, GlideBy = 0;
};

}

#endif

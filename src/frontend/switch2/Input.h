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

#ifndef SWITCH2_INPUT_H
#define SWITCH2_INPUT_H

#include <switch.h>

namespace Switch2
{

// The first controller (or handheld mode) and the touch screen.
class Input
{
public:
    void Init();
    void Update();

    // HidNpadButton bits pressed this frame / held.
    u64 Down() const { return ButtonsDown; }
    u64 Held() const { return ButtonsHeld; }

    // The right stick, -1 to 1: x to the right, y up.
    void GetRightStick(float& x, float& y) const;
    // Played with the Joy-Con attached to the console, whose sticks turn with
    // the screen when the console is held in portrait.
    bool Attached() const { return padIsHandheld(&Pad); }

    // The first finger on the screen until it is lifted, then another that is
    // down; scaled to a surface of the given size.
    bool GetTouch(int surfaceWidth, int surfaceHeight, int& x, int& y) const;
    // Whether the touch went over to another finger in this frame. For the
    // menus the first one was lifted then, and not moved to the other's place.
    bool TouchChangedFinger() const { return FingerChanged; }

private:
    PadState Pad;
    u64 ButtonsDown = 0;
    u64 ButtonsHeld = 0;

    bool Touching = false;
    int TouchX = 0, TouchY = 0;
    u32 Finger = 0;
    bool FingerChanged = false;
};

}

#endif

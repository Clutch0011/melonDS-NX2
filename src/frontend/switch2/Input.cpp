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

#include "Input.h"

#include "Platform.h"

using melonDS::Platform::Log;
using melonDS::Platform::LogLevel;

namespace Switch2
{

// Touch coordinates are requested in this range and scaled to the surface.
constexpr int kTouchRangeWidth = 1280;
constexpr int kTouchRangeHeight = 720;

void Input::Init()
{
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&Pad);

    // Must come before hidInitializeTouchScreen.
    Result rc = hidSetTouchScreenOutputRanges(kTouchRangeWidth, kTouchRangeHeight);
    if (R_FAILED(rc))
        Log(LogLevel::Warn, "hidSetTouchScreenOutputRanges failed (0x%x)\n", rc);
    hidInitializeTouchScreen();
}

void Input::Update()
{
    padUpdate(&Pad);
    const u64 heldBefore = ButtonsHeld;
    ButtonsHeld = padGetButtons(&Pad) | InjectedButtons;
    ButtonsDown = padGetButtonsDown(&Pad) | (InjectedButtons & ~heldBefore);

    HidTouchScreenState state = {};
    const bool wasTouching = Touching;
    Touching = FingerChanged = false;
    if (hidGetTouchScreenStates(&state, 1) && state.count > 0)
    {
        const HidTouchState* touch = &state.touches[0];
        for (int i = 1; wasTouching && i < state.count && i < (int)std::size(state.touches); i++)
            if (state.touches[i].finger_id == Finger)
                touch = &state.touches[i];
        Touching = true;
        FingerChanged = wasTouching && touch->finger_id != Finger;
        Finger = touch->finger_id;
        TouchX = touch->x;
        TouchY = touch->y;
    }
    else if (InjectedTouch)
    {
        // The link's finger: one finger, kept until it lifts.
        Touching = true;
        Finger = 0xFFFFFFFF;
        TouchX = InjectedX;
        TouchY = InjectedY;
    }
}

void Input::GetRightStick(float& x, float& y) const
{
    const HidAnalogStickState stick = padGetStickPos(&Pad, 1);
    x = (float)stick.x / JOYSTICK_MAX;
    y = (float)stick.y / JOYSTICK_MAX;
}

bool Input::GetTouch(int surfaceWidth, int surfaceHeight, int& x, int& y) const
{
    if (!Touching)
        return false;

    x = TouchX * surfaceWidth / kTouchRangeWidth;
    y = TouchY * surfaceHeight / kTouchRangeHeight;
    return true;
}

}

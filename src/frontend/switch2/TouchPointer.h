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

#ifndef SWITCH2_TOUCHPOINTER_H
#define SWITCH2_TOUCHPOINTER_H

#include <switch/types.h>

#include "UiRender.h"

namespace Switch2
{

// The right stick as a stylus: it moves a pointer over the DS's touch screen,
// and a button (Bind::PointerTouch) touches the screen there; held while the
// stick moves, it drags.
//
// How it moves and what it looks like are taken from Kaizhar, wowilookgood's
// 3DS emulator for the Switch 2 (https://github.com/wowilookgood/kaizhar,
// switch_platform.c and DrawCursor in renderer_vulkan.cpp, Copyright 2026
// wowilookgood, GPLv2 or any later version). The inverting cross comes from
// Citra, which Kaizhar is based on.
//
// Speed, in widths of the touch screen a second, so the same with every
// layout: nothing inside the dead zone, then the square of the tilt, up to
// the whole width in kTravel seconds. The finger comes first: while it is on
// the touch screen the pointer is hidden and does nothing.
class TouchPointer
{
public:
    enum Style { Invert, Cross, Ring, Arrow, Crosshair }; // the values of PointerStyle
    static constexpr float kTravel[] = {1.f, 0.7f, 0.5f, 0.35f}; // of PointerSpeed
    static constexpr float kSizes[] = {1.f, 1.5f, 2.5f};         // of PointerSize

    void SetLook(int speed, int style, int size);
    // At the start of a game: hidden, in the middle of the screen.
    void Reset();
    void Hide() { Shown = false; }

    // Once a frame. The stick as the player sees the picture: x to the right,
    // y down. press: the button is held; finger: a finger is on the touch
    // screen. screen: Video::BottomScreen.
    void Update(float stickX, float stickY, bool press, bool finger, const float* screen, u64 nowUS);

    // Whether it touches, and the pixel of the DS's screen.
    bool Touching(int& x, int& y) const;

    void Draw(UiRender& ui, const float* screen);

    // The picture of a style, for size pixels an arm of the cross, with the
    // point it touches in its middle. side: its width and height.
    static UiTexture MakeImage(Style style, float unit, int& side);

private:
    static constexpr float kDeadZone = 0.15f;
    static constexpr u64 kShownUS = 3000000; // how long it stays after its last use

    float Travel = kTravel[1], Size = kSizes[0];
    Style Look = Invert;

    float X = 128, Y = 96; // on the DS's screen, in its pixels
    bool Shown = false;
    // The press that brings a hidden pointer back only shows where it is; the
    // next one touches.
    bool Armed = false;
    bool Pressed = false;
    u64 LastUpdate = 0, LastUsed = 0;

    // The picture made last, and what for.
    UiTexture Image;
    int ImageSide = 0;
    Style ImageStyle = Invert;
    float ImageUnit = 0;
};

}

#endif

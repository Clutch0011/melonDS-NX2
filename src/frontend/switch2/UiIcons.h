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

#ifndef SWITCH2_UIICONS_H
#define SWITCH2_UIICONS_H

#include <stdint.h>

#include "third_party/stb_truetype.h"

namespace Switch2
{

// Icons that UiFont draws as characters, in the color asked for: the
// Switch's buttons (Kenney's Input Prompts, CC0), the arrows on the
// Joy-Cons of ButtonMap, a tick and a star. Private-use codepoints, apart from
// those of the console's button font (U+E0xx). They are kept as paths (UiIconPaths.inc)
// and filled at the size asked for, so they are sharp at 1x and 1.5x. No
// dependency on the console: tools/switch2-icons-preview.cpp draws them on
// a PC.
namespace UiIcons
{

// In the order of UiIconPaths.inc.
enum Icon : uint32_t
{
    A = 0xF8A0, B, X, Y, L, R, ZL, ZR, Plus, Minus, SL, SR,
    Up, Down, Left, Right,
    StickL, StickLUp, StickLDown, StickLLeft, StickLRight, StickLPress,
    StickR, StickRUp, StickRDown, StickRLeft, StickRRight, StickRPress,
    Directions, // the direction buttons together
    Faces,      // A, B, X and Y together
    ArrowUp, ArrowRight, ArrowDown, ArrowLeft,
    Tick,
    Star, StarHollow,
    End,
};

inline bool Has(uint32_t codepoint)
{
    return codepoint >= A && codepoint < End;
}

// The bitmap's box from the pen on the baseline (y down), and the advance,
// in pixels, for an em of pixelSize pixels. The icon's own box is one em
// wide and high, its middle half a capital's height above the baseline.
// shiftX and shiftY move the icon by a part of a pixel.
struct Box
{
    int X0 = 0, Y0 = 0, W = 0, H = 0;
    float Advance = 0;
};
Box Measure(uint32_t codepoint, int pixelSize, float shiftX = 0, float shiftY = 0);

// The alpha mask (W x H bytes of Measure) into out.
void Render(uint32_t codepoint, int pixelSize, uint8_t* out, float shiftX = 0, float shiftY = 0);

// The middle of the icon's box from the pen on the baseline, in ems.
constexpr float kMiddleX = 0.5f, kMiddleY = -0.357f;

}

}

#endif

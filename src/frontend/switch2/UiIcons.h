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

// Icons that UiFont draws as characters of the text, in its colour: a
// label may hold one. None does at present (the stick press is written
// out, "L Stick Click", in Config.cpp's kButtonNames); kept for when one
// is wanted. Private-use
// codepoints, apart from those of the console's button font (U+E0xx).
// Drawn from shapes at the size asked for, so they stay sharp at 1x and
// 1.5x. No dependency on the console: tools/switch2-icons-preview.cpp
// draws them on a PC.
namespace UiIcons
{

constexpr uint32_t kStickLPress = 0xF8F0; // pressing the left stick in (L3)
constexpr uint32_t kStickRPress = 0xF8F1; // the right stick (R3)

// UTF-8 of the two, for labels.
#define SWITCH2_ICON_STICK_L_PRESS "\xEF\xA3\xB0"
#define SWITCH2_ICON_STICK_R_PRESS "\xEF\xA3\xB1"

bool Has(uint32_t codepoint);

// The bitmap's box from the pen on the baseline (y down), and the advance,
// in pixels, for an em of pixelSize pixels.
struct Box
{
    int X0 = 0, Y0 = 0, W = 0, H = 0;
    float Advance = 0;
};
Box Measure(uint32_t codepoint, int pixelSize);

// The alpha mask (W x H bytes of Measure) into out. letterFace: the face
// of the letter on the stick (the medium weight).
void Render(uint32_t codepoint, int pixelSize, const stbtt_fontinfo& letterFace, uint8_t* out);

}

}

#endif

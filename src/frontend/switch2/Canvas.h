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

#ifndef SWITCH2_CANVAS_H
#define SWITCH2_CANVAS_H

#include <vector>

#include <switch/types.h>

namespace Switch2
{

// A CPU-side image for frontend screens, in the same 32-bit BGRA format as
// the DS framebuffers (0xAARRGGBB). Text uses the 12-pixel OSD font of the
// Qt frontend.
class Canvas
{
public:
    static constexpr int kLineHeight = 14;

    Canvas(int width, int height);

    // Changes the size; the content is lost.
    void Resize(int width, int height);

    void Clear(u32 color);
    void FillRect(int x, int y, int w, int h, u32 color);

    // Draws text with its top-left corner at (x, y), cut at maxWidth pixels
    // when maxWidth > 0. Returns the width drawn.
    int DrawText(int x, int y, const char* text, u32 color, int maxWidth = 0);
    static int TextWidth(const char* text);

    int Width() const { return W; }
    int Height() const { return H; }
    const u32* Pixels() const { return Data.data(); }

private:
    int W, H;
    std::vector<u32> Data;
};

}

#endif

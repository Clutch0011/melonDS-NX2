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

#include "Canvas.h"

#include <algorithm>

// The OSD font: for each character from 0x10 to 0x7F, 16 u16 values: the
// glyph width, three unused values, then 12 rows with bit n = column n.
#include "qt_sdl/font.h"

namespace Switch2
{

constexpr int kSpaceWidth = 6;

static const unsigned short* Glyph(char c)
{
    u32 ch = (unsigned char)c;
    if (ch < 0x10 || ch > 0x7E)
        ch = 0x7F;
    return &::font[(ch - 0x10) << 4];
}

// Advance of one character, with a pixel of space on each side.
static int GlyphAdvance(char c)
{
    if (c == ' ')
        return kSpaceWidth;
    int width = Glyph(c)[0];
    return width ? width + 2 : kSpaceWidth;
}

Canvas::Canvas(int width, int height) : W(width), H(height), Data(width * height, 0xFF000000)
{
}

void Canvas::Resize(int width, int height)
{
    if (width == W && height == H)
        return;
    W = width;
    H = height;
    Data.assign((size_t)width * height, 0xFF000000);
}

void Canvas::Clear(u32 color)
{
    std::fill(Data.begin(), Data.end(), color);
}

void Canvas::FillRect(int x, int y, int w, int h, u32 color)
{
    int x0 = std::max(x, 0), y0 = std::max(y, 0);
    int x1 = std::min(x + w, W), y1 = std::min(y + h, H);
    for (int py = y0; py < y1; py++)
        std::fill(&Data[py * W + x0], &Data[py * W + x1], color);
}

int Canvas::TextWidth(const char* text)
{
    int w = 0;
    for (const char* p = text; *p; p++)
        w += GlyphAdvance(*p);
    return w;
}

int Canvas::DrawText(int x, int y, const char* text, u32 color, int maxWidth)
{
    int startX = x;
    for (const char* p = text; *p; p++)
    {
        int advance = GlyphAdvance(*p);
        if (maxWidth > 0 && (x - startX) + advance > maxWidth)
            break;

        const unsigned short* glyph = Glyph(*p);
        int width = (*p == ' ') ? 0 : glyph[0];
        for (int row = 0; row < 12; row++)
        {
            int py = y + 1 + row;
            if (py < 0 || py >= H)
                continue;

            unsigned short bits = glyph[4 + row];
            for (int col = 0; col < width; col++)
            {
                int px = x + 1 + col;
                if ((bits & (1 << col)) && px >= 0 && px < W)
                    Data[py * W + px] = color;
            }
        }

        x += advance;
    }
    return x - startX;
}

}

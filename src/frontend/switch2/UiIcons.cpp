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

#include "UiIcons.h"

#include <algorithm>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace Switch2
{
namespace UiIcons
{

namespace
{

const char* const kPaths[] = {
#include "UiIconPaths.inc"
};
static_assert(sizeof(kPaths) / sizeof(kPaths[0]) == End - A, "a path per icon");

constexpr float kPathBox = 64; // the side of the paths' box
constexpr float kUnits = 100;  // stb_truetype's outlines are whole numbers

// A path as an outline of stb_truetype, and the box around it, both in
// kUnits of the path's units.
struct Outline
{
    std::vector<stbtt_vertex> Vertices;
    int X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
};

Outline Parse(const char* path)
{
    Outline o;
    auto number = [&]() {
        char* end = nullptr;
        const float v = strtof(path, &end);
        path = end;
        return (int)lroundf(v * kUnits);
    };
    bool first = true;
    while (*path)
    {
        const char command = *path++;
        if (command != 'M' && command != 'L' && command != 'Q')
            continue; // a space
        // A command's numbers may follow each other without its letter.
        do
        {
            stbtt_vertex v;
            memset(&v, 0, sizeof(v));
            v.type = command == 'M' ? STBTT_vmove : command == 'L' ? STBTT_vline : STBTT_vcurve;
            if (command == 'Q')
            {
                v.cx = (stbtt_vertex_type)number();
                v.cy = (stbtt_vertex_type)number();
            }
            v.x = (stbtt_vertex_type)number();
            v.y = (stbtt_vertex_type)number();
            o.Vertices.push_back(v);
            auto include = [&](int x, int y) {
                o.X0 = first ? x : std::min(o.X0, x);
                o.Y0 = first ? y : std::min(o.Y0, y);
                o.X1 = first ? x : std::max(o.X1, x);
                o.Y1 = first ? y : std::max(o.Y1, y);
                first = false;
            };
            include(v.x, v.y);
            if (command == 'Q') // the curve stays within its control points
                include(v.cx, v.cy);
            while (*path == ' ')
                path++;
        } while (*path && (*path == '-' || (*path >= '0' && *path <= '9')));
    }
    return o;
}

const Outline& OutlineOf(uint32_t codepoint)
{
    static Outline outlines[End - A];
    Outline& o = outlines[codepoint - A];
    if (o.Vertices.empty())
        o = Parse(kPaths[codepoint - A]);
    return o;
}

}

Box Measure(uint32_t codepoint, int pixelSize, float shiftX, float shiftY)
{
    Box b;
    if (!Has(codepoint) || pixelSize <= 0)
        return b;
    const Outline& o = OutlineOf(codepoint);
    const float scale = pixelSize / (kPathBox * kUnits);
    const float left = (kMiddleX - 0.5f) * pixelSize + shiftX, top = (kMiddleY - 0.5f) * pixelSize + shiftY;
    b.X0 = (int)floorf(left + o.X0 * scale);
    b.Y0 = (int)floorf(top + o.Y0 * scale);
    b.W = (int)ceilf(left + o.X1 * scale) - b.X0;
    b.H = (int)ceilf(top + o.Y1 * scale) - b.Y0;
    b.Advance = (float)pixelSize;
    return b;
}

void Render(uint32_t codepoint, int pixelSize, uint8_t* out, float shiftX, float shiftY)
{
    const Box b = Measure(codepoint, pixelSize, shiftX, shiftY);
    if (b.W <= 0 || b.H <= 0)
        return;
    // A copy: stb_truetype takes the outline without const.
    std::vector<stbtt_vertex> vertices = OutlineOf(codepoint).Vertices;
    const float scale = pixelSize / (kPathBox * kUnits);
    const float left = (kMiddleX - 0.5f) * pixelSize + shiftX, top = (kMiddleY - 0.5f) * pixelSize + shiftY;
    memset(out, 0, (size_t)b.W * b.H);
    stbtt__bitmap bitmap;
    bitmap.w = b.W;
    bitmap.h = b.H;
    bitmap.stride = b.W;
    bitmap.pixels = out;
    stbtt_Rasterize(&bitmap, 0.2f, vertices.data(), (int)vertices.size(), scale, scale, left, top, b.X0, b.Y0, 0,
                    nullptr);
}

}
}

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
#include <string.h>
#include <vector>

namespace Switch2
{
namespace UiIcons
{

namespace
{

// The stick pressed in, in ems from the pen on the baseline (y down): the
// stick's top seen from above, a disk with its letter cut out, and a
// solid arrowhead above it pointing down, pushing it in.
constexpr float kAdvance = 1.0f;
constexpr float kDiskX = 0.50f, kDiskY = -0.31f, kDiskR = 0.33f;
constexpr float kArrowTip = -0.69f, kArrowTop = -0.90f, kArrowHalf = 0.17f;
constexpr float kLetterCap = 0.36f; // the letter's height
constexpr float kCapRatio = 0.714f; // Noto Sans: cap height / em

float Clamp01(float v)
{
    return v < 0 ? 0 : (v > 1 ? 1 : v);
}

// Signed distance to the line through a and b (y down): negative on the
// side a clockwise polygon on screen has inside.
float EdgeDistance(float px, float py, float ax, float ay, float bx, float by)
{
    const float ex = bx - ax, ey = by - ay;
    const float len = sqrtf(ex * ex + ey * ey);
    return ((px - ax) * ey - (py - ay) * ex) / len;
}

}

bool Has(uint32_t codepoint)
{
    return codepoint == kStickLPress || codepoint == kStickRPress;
}

Box Measure(uint32_t codepoint, int pixelSize)
{
    Box b;
    if (!Has(codepoint) || pixelSize <= 0)
        return b;
    const float px = (float)pixelSize;
    const float left = std::min(kDiskX - kDiskR, kDiskX - kArrowHalf) * px;
    const float right = std::max(kDiskX + kDiskR, kDiskX + kArrowHalf) * px;
    const float top = kArrowTop * px;
    const float bottom = (kDiskY + kDiskR) * px;
    b.X0 = (int)floorf(left) - 1;
    b.Y0 = (int)floorf(top) - 1;
    b.W = (int)ceilf(right) + 1 - b.X0;
    b.H = (int)ceilf(bottom) + 1 - b.Y0;
    b.Advance = kAdvance * px;
    return b;
}

void Render(uint32_t codepoint, int pixelSize, const stbtt_fontinfo& letterFace, uint8_t* out)
{
    const Box b = Measure(codepoint, pixelSize);
    if (b.W <= 0 || b.H <= 0)
        return;
    const float px = (float)pixelSize;
    const float cx = kDiskX * px, cy = kDiskY * px, r = kDiskR * px;
    // The arrowhead: top left, top right, tip (inside, every edge's
    // distance is negative).
    const float ax = (kDiskX - kArrowHalf) * px, ay = kArrowTop * px;
    const float bx = (kDiskX + kArrowHalf) * px, by = kArrowTop * px;
    const float tx = kDiskX * px, ty = kArrowTip * px;

    // The letter, centred on the disk (by its ink, at a subpixel offset).
    const int letter = codepoint == kStickLPress ? 'L' : 'R';
    const float letterScale = stbtt_ScaleForMappingEmToPixels(&letterFace, kLetterCap / kCapRatio * px);
    int lx0 = 0, ly0 = 0, lx1 = 0, ly1 = 0;
    stbtt_GetCodepointBitmapBox(&letterFace, letter, letterScale, letterScale, &lx0, &ly0, &lx1, &ly1);
    int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
    stbtt_GetCodepointBox(&letterFace, letter, &ix0, &iy0, &ix1, &iy1);
    // Ink centre in pixels (y down) from the letter's origin.
    const float inkX = (ix0 + ix1) * 0.5f * letterScale, inkY = -(iy0 + iy1) * 0.5f * letterScale;
    // The letter's origin in the icon's pixel space, split into a whole
    // part (the bitmap's place) and a subpixel shift.
    const float originX = cx - inkX, originY = cy - inkY;
    const float wholeX = floorf(originX), wholeY = floorf(originY);
    const float shiftX = originX - wholeX, shiftY = originY - wholeY;
    int sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
    stbtt_GetCodepointBitmapBoxSubpixel(&letterFace, letter, letterScale, letterScale, shiftX, shiftY, &sx0, &sy0,
                                        &sx1, &sy1);
    const int lw = sx1 - sx0, lh = sy1 - sy0;
    std::vector<uint8_t> letterMask((size_t)std::max(lw, 0) * std::max(lh, 0));
    if (lw > 0 && lh > 0)
        stbtt_MakeCodepointBitmapSubpixel(&letterFace, letterMask.data(), lw, lh, lw, letterScale, letterScale,
                                          shiftX, shiftY, letter);
    // Where the letter bitmap's top left falls in the icon's pixel space.
    const int letterLeft = (int)wholeX + sx0, letterTop = (int)wholeY + sy0;

    for (int j = 0; j < b.H; j++)
        for (int i = 0; i < b.W; i++)
        {
            const int x = b.X0 + i, y = b.Y0 + j; // pixel, from the pen
            const float pxc = x + 0.5f, pyc = y + 0.5f;
            const float dist = sqrtf((pxc - cx) * (pxc - cx) + (pyc - cy) * (pyc - cy));
            float disk = Clamp01(r - dist + 0.5f);
            const int li = x - letterLeft, lj = y - letterTop;
            if (disk > 0 && li >= 0 && lj >= 0 && li < lw && lj < lh)
                disk *= 1.f - letterMask[(size_t)lj * lw + li] / 255.f;
            const float d = std::max({EdgeDistance(pxc, pyc, ax, ay, bx, by), EdgeDistance(pxc, pyc, bx, by, tx, ty),
                                      EdgeDistance(pxc, pyc, tx, ty, ax, ay)});
            const float arrow = Clamp01(0.5f - d);
            out[(size_t)j * b.W + i] = (uint8_t)lrintf(std::max(disk, arrow) * 255.f);
        }
}

}
}

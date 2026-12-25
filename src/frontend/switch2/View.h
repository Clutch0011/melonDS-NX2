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

#ifndef SWITCH2_VIEW_H
#define SWITCH2_VIEW_H

#include <stdint.h>

namespace Switch2
{

// The Switch's screen as the player sees it when the console is held turned
// (Settings > Display > Switch position). Turn is how far everything drawn
// is turned on the surface to stand upright for the player, in quarter turns
// clockwise, as ScreenRotation: 3 (270 degrees) with the console's left side
// up, 1 with its right side up. In the view, x goes right and y down.
struct View
{
    int Turn = 0;
    int SurfaceWidth = 0, SurfaceHeight = 0; // pixels

    bool Tall() const { return Turn & 1; }
    int Width() const { return Tall() ? SurfaceHeight : SurfaceWidth; }
    int Height() const { return Tall() ? SurfaceWidth : SurfaceHeight; }

    // A pixel of the surface (a touch) in the view.
    void FromSurface(int& x, int& y) const
    {
        const int sx = x, sy = y;
        switch (Turn & 3)
        {
        case 1: x = sy; y = SurfaceWidth - 1 - sx; break;
        case 2: x = SurfaceWidth - 1 - sx; y = SurfaceHeight - 1 - sy; break;
        case 3: x = SurfaceHeight - 1 - sy; y = sx; break;
        default: break;
        }
    }

    // A direction on the surface, x to the right and y down, in the view.
    void DirectionFromSurface(float& x, float& y) const
    {
        const float sx = x, sy = y;
        switch (Turn & 3)
        {
        case 1: x = sy; y = -sx; break;
        case 2: x = -sx; y = -sy; break;
        case 3: x = -sy; y = sx; break;
        default: break;
        }
    }

    // A rectangle of the view on the surface, both from the top left.
    void RectToSurface(int& x, int& y, int& w, int& h) const
    {
        const int vx = x, vy = y, vw = w, vh = h;
        switch (Turn & 3)
        {
        case 1: x = SurfaceWidth - vy - vh; y = vx; w = vh; h = vw; break;
        case 2: x = SurfaceWidth - vx - vw; y = SurfaceHeight - vy - vh; break;
        case 3: x = vy; y = SurfaceHeight - vx - vw; w = vh; h = vw; break;
        default: break;
        }
    }

    // The turn for a shader: a mat2 (by columns) for positions in
    // normalized device coordinates of the view (y up).
    const float* Matrix() const
    {
        static const float kTurns[4][4] = {{1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
        return kTurns[Turn & 3];
    }
};

// The directions (D-pad, left and right stick) among the pad's buttons,
// libnx's HidNpadButton: four bits each, in the order left, up, right, down.
constexpr uint64_t kPadDirections = 0xFFFull << 12;

// The directions as the player sees them with the console turned and the
// buttons turned with it: with its left side up, its up button points right.
constexpr uint64_t TurnDirections(uint64_t buttons, int turn)
{
    turn &= 3;
    uint64_t out = buttons & ~kPadDirections;
    for (int shift = 12; shift < 24; shift += 4)
    {
        const uint64_t d = (buttons >> shift) & 0xF;
        out |= (((d >> turn) | (d << (4 - turn))) & 0xF) << shift;
    }
    return out;
}

}

#endif

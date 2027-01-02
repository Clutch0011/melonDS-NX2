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

#ifndef SWITCH2_USBPLAY_H
#define SWITCH2_USBPLAY_H

#include <algorithm>

#include "types.h"

namespace Switch2
{

// Made-up play for the USB test link: a direction and buttons, or the pen,
// for 4 to 40 frames each, the same for the same seed. The same numbers as
// RANDIN in the PC harness (docs/gltest/main.cpp), so that the console and
// the PC can run the same frames. No Select, and Start alone and seldom: no
// soft reset, few pauses.
class MadeUpPlay
{
public:
    explicit MadeUpPlay(int seed) : Rng((melonDS::u32)seed * 2654435761u + 1) {}

    // The next frame's input (keyMask active-low, as Emulator::SetInput).
    void Next(melonDS::u32& keyMask, bool& touching, int& x, int& y)
    {
        using melonDS::u32;
        if (Left == 0)
        {
            Left = 4 + Random(37);
            Keys = 0;
            Pen = false;
            static const melonDS::u16 dirs[12] = {0x10, 0x20, 0x40, 0x80, 0x10, 0x20, 0x40, 0x80, 0x50, 0x60, 0x90, 0xA0};
            static const u32 others[5] = {0x002, 0x400, 0x800, 0x100, 0x200};
            const u32 what = Random(100);
            if (what < 25)
            {
                Pen = true;
                X = 8 + (int)Random(240);
                Y = 8 + (int)Random(176);
                DX = Random(2) ? 0 : (int)Random(9) - 4;
                DY = DX ? (int)Random(9) - 4 : 0;
            }
            else if (what < 27)
            {
                Keys = 0x008;
                Left = 6;
            }
            else if (what >= 35)
            {
                if (what < 80)
                    Keys |= dirs[Random(12)];
                if (what >= 55)
                    Keys |= Random(2) ? 0x001 : others[Random(5)];
            }
        }
        Left--;
        keyMask = 0xFFF & ~Keys;
        touching = Pen;
        if (Pen)
        {
            x = std::clamp(X, 0, 255);
            y = std::clamp(Y, 0, 191);
            X += DX;
            Y += DY;
        }
    }

private:
    melonDS::u32 Random(melonDS::u32 n)
    {
        Rng ^= Rng << 13;
        Rng ^= Rng >> 17;
        Rng ^= Rng << 5;
        return (melonDS::u32)(((melonDS::u64)Rng * n) >> 32);
    }

    melonDS::u32 Rng;
    melonDS::u32 Left = 0, Keys = 0;
    int X = 0, Y = 0, DX = 0, DY = 0;
    bool Pen = false;
};

}

#endif

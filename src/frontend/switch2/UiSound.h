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

#ifndef SWITCH2_UISOUND_H
#define SWITCH2_UISOUND_H

#include <switch.h>

namespace Switch2
{

// The menus' sounds: a short click each time the cursor moves to another item
// or a button does something (the library, the settings, the in-game menu). The audio thread mixes it
// over whatever it plays, game or silence, so it sounds in every menu. The
// click is a 10 ms CC0 sample (UiSoundData.h), chosen by ear on 2026-12-05
// from the candidates in docs/sfx (local notes).
namespace UiSound
{

// Settings > Interface > Menu sounds: 0 off, 1 quiet, 2 normal, 3 loud
// (main thread).
void SetLevel(int level);

// The cursor moved or a button did something (main thread). A click still
// playing starts again.
void Click();

// Adds the click, if one is playing, into a buffer of stereo frames that is
// ready to play (audio thread).
void Mix(s16* stereo, int frames, double rate);

}

}

#endif

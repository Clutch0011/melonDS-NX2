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

// Sounds built into the program, 16-bit mono at 44100 Hz (UiSound.cpp).

// An achievement was unlocked: RetroArch's sound for it, sounds/unlock.ogg of
// github.com/libretro/retroarch-assets (added there by meleu, 2020), CC BY 4.0
// (credited in README.md), decoded and its two equal channels made one.
_Alignas(2) const unsigned char kUnlockSound[] = {
#embed "../../../res/switch2/sounds/unlock.s16"
};
const unsigned long kUnlockSoundSize = sizeof(kUnlockSound);

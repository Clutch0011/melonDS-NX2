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

#ifndef SWITCH2_THEME_H
#define SWITCH2_THEME_H

#include <switch/types.h>

namespace Switch2
{

// The frontend's colors, 0xAARRGGBB.
struct Palette
{
    u32 Ground;    // the main area
    u32 Sidebar;   // the left column
    u32 Panel;     // the detail panel, dialogs
    u32 Line;      // rules between areas
    u32 Ink;       // text
    u32 Dim;       // secondary text
    u32 Faint;     // disabled text
    u32 Accent;    // focus ring, values, the main button
    u32 AccentInk; // text on the accent color
    u32 Selection; // the focused row's fill
    u32 Active;    // the current sidebar entry's fill
    u32 Chip;      // button hint discs
    u32 ChipInk;   // the letter on them
    u32 Warn;      // errors and destructive choices
    u32 Folder;    // folder icons
    u32 IconTile;  // behind ROM icons
    u32 Path;      // where a setting is, within a text ("Settings > Display")
    u32 New;       // what is new, within a text
    u32 Done;      // an achievement that is unlocked
};

// Follows the system's theme (System Settings > Themes: Basic White or
// Basic Black), read once at startup.
namespace Theme
{
    // The app icon's colors (res/switch2/icon.jpg, the two DS screens), for
    // the pictures in the settings: the right Joy-Con and the top screen,
    // the left one and the bottom screen.
    constexpr u32 kIconRed = 0xFFC84A4C;
    constexpr u32 kIconBlue = 0xFF1EB4C3;

    void Load();
    bool Dark();
    const Palette& Colors();
}

}

#endif

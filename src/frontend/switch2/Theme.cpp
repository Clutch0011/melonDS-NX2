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

#include "Theme.h"

#include <switch.h>

#include "Log.h"

namespace Switch2
{

namespace
{

// Red, after the melon logo. Body text, values and button hints on any of
// the backgrounds (Ground, Sidebar, Panel, Selection, Active) stay at 4.5:1
// or more in both (checked with the WCAG formula); Faint is for disabled
// text only.
const Palette kDark = {
    .Ground    = 0xFF1F1A1B,
    .Sidebar   = 0xFF181415,
    .Panel     = 0xFF272122,
    .Line      = 0xFF3A3133,
    .Ink       = 0xFFF3EEEE,
    .Dim       = 0xFFB3A7A8,
    .Faint     = 0xFF7D7172,
    .Accent    = 0xFFFF5C63,
    .AccentInk = 0xFF1A1213,
    .Selection = 0xFF3D2427,
    .Active    = 0xFF2E2729,
    .Chip      = 0xFFF3EEEE,
    .ChipInk   = 0xFF181415,
    .Warn      = 0xFFF2C14E,
    .Folder    = 0xFFF2C14E,
    .IconTile  = 0xFF332B2D,
    .Path      = 0xFF7CC4F5,
    .New       = 0xFF7ED389,
    .Done      = 0xFF4DA8F0,
};

const Palette kLight = {
    .Ground    = 0xFFF5F0F0,
    .Sidebar   = 0xFFEDE6E6,
    .Panel     = 0xFFFFFFFF,
    .Line      = 0xFFDCCFD0,
    .Ink       = 0xFF241C1D,
    .Dim       = 0xFF5A4E4F,
    .Faint     = 0xFF8F8283,
    .Accent    = 0xFFB3202F,
    .AccentInk = 0xFFFFFFFF,
    .Selection = 0xFFF9E1E3,
    .Active    = 0xFFEAE0E1,
    .Chip      = 0xFF2E2526,
    .ChipInk   = 0xFFFFFFFF,
    .Warn      = 0xFF825700,
    .Folder    = 0xFFC98A00,
    .IconTile  = 0xFFE0D6D7,
    .Path      = 0xFF0B5C9E,
    .New       = 0xFF1C6E30,
    .Done      = 0xFF1467B3,
};

bool IsDark = true;

}

void Theme::Load()
{
    ColorSetId id = ColorSetId_Dark;
    Result rc = setsysInitialize();
    if (R_SUCCEEDED(rc))
    {
        rc = setsysGetColorSetId(&id);
        setsysExit();
    }
    if (R_FAILED(rc))
    {
        LogPrint("theme: cannot read the system theme (0x%x); dark\n", rc);
        IsDark = true;
        return;
    }
    IsDark = id != ColorSetId_Light;
    LogPrint("theme: %s (system setting)\n", IsDark ? "dark" : "light");
}

bool Theme::Dark()
{
    return IsDark;
}

const Palette& Theme::Colors()
{
    return IsDark ? kDark : kLight;
}

}

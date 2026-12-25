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

#ifndef SWITCH2_DISPLAY_H
#define SWITCH2_DISPLAY_H

#include "Config.h"
#include "ScreenLayout.h"
#include "View.h"

namespace Switch2
{

// How the DS screens are laid out (the Display settings).
struct DisplaySettings
{
    int Turn = 0;           // View::Turn, for the Switch held turned: all below is as the player sees it
    ScreenLayoutType Layout = screenLayout_Natural;
    ScreenSizing Sizing = screenSizing_Even; // screenSizing_Auto follows the game
    ScreenRotation Rotation = screenRot_0Deg; // the DS's pictures only
    int Gap = 0;            // pixels of the surface at 720p
    bool Swap = false;
    float AspectTop = 1.f;  // width relative to 4:3
    float AspectBottom = 1.f;
    bool Integer = false;
    bool Linear = false;    // filtering

    bool operator==(const DisplaySettings& o) const
    {
        return Turn == o.Turn && Layout == o.Layout && Sizing == o.Sizing && Rotation == o.Rotation && Gap == o.Gap &&
               Swap == o.Swap && AspectTop == o.AspectTop && AspectBottom == o.AspectBottom &&
               Integer == o.Integer && Linear == o.Linear;
    }
};

// The Display settings as Video takes them. autoTurn: for Auto-rotate
// (Tilt::Turn).
DisplaySettings DisplayFrom(const SettingValues& v, int autoTurn);

// The Swap screens hotkey: the other screen large, or the one shown, for the
// running game only. Settings > Display keeps its value; the hotkey's holds,
// whatever else changes, until Sizing is set to something else.
class SwappedSizing
{
public:
    // The hotkey, for the screens as they are now. autoSizing: what
    // screenSizing_Auto is now.
    void Press(DisplaySettings& display, ScreenSizing autoSizing);
    // For the screens as the settings have them.
    void Apply(DisplaySettings& display);
    // The game has ended.
    void Clear() { On = false; }

private:
    bool On = false;
    ScreenSizing Set = screenSizing_Even; // the setting it stands in for
    ScreenSizing Now = screenSizing_Even;
};

// Where the DS screens go on the view (the surface with display.Turn), for
// the game (Video) and the picture of it in Settings. autoSizing: what
// screenSizing_Auto is now.
void SetupLayout(ScreenLayout& layout, const DisplaySettings& display, const View& view, ScreenSizing autoSizing);

}

#endif

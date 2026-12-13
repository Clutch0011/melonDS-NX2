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

#ifndef SWITCH2_BUTTONMAP_H
#define SWITCH2_BUTTONMAP_H

#include "Config.h"

namespace Switch2
{

class UiFont;
class UiRender;

// The two Joy-Cons with what every button does (Config's Bind values): what
// a button does alone, next to it, and the hotkeys of several buttons held
// together below. On the Joy-Cons, a button with a DS key shows that key, a
// button that does something else a dot.
// grip: for a game with the Guitar Grip in the GBA slot. The grip's buttons
// have its colors then and no DS key, as in the game (Controls); without it
// the pictures leave the grip out.
namespace ButtonMap
{

// In the settings' help panel, in this box. selected: its buttons are lit
// (Bind::Count for none).
void DrawSmall(UiRender& ui, UiFont& font, const BindValues& binds, bool grip, Bind selected, float x, float y,
               float w, float h);

// On the whole width of the screen, from y to bottom, with room for longer
// names and for buttons that do more than one thing. values: how Fast-forward
// works is told next to its button.
void DrawLarge(UiRender& ui, UiFont& font, const BindValues& binds, bool grip, const SettingValues& values, float y,
               float bottom);

// The Guitar Grip's four buttons side by side in this width, their middles at
// y: each one's color and the Switch buttons that press it.
void DrawGrip(UiRender& ui, UiFont& font, const BindValues& binds, float x, float y, float w);

}

}

#endif

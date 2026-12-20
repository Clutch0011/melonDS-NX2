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

#ifndef SWITCH2_UPDATENOTICE_H
#define SWITCH2_UPDATENOTICE_H

#include <string>
#include <vector>

#include <switch/types.h>

#include "UiRender.h"

namespace Switch2
{

class UiFont;

// The window over the library at the first start after an update from 2.0 or
// before: Auto-rotate is new, Rotation is two settings now, and whose
// settings Config::Load had to move (Config::FromOldFile). The file is in
// today's form by then, so the next start does not show it. Drawn turned as
// the Switch is held; in portrait the list is below the text.
class UpdateNotice
{
public:
    // What was moved: for a game, or for all games.
    struct Row
    {
        std::string Title;
        const u8* Icon = nullptr; // 32x32 RGBA, read by Open; null without one
        int Degrees = 0;          // the old rotation
        int Position = 0;         // SwitchPositionChoice now
    };

    explicit UpdateNotice(UiFont& font) : Font(font) {}
    ~UpdateNotice() { Close(); }
    UpdateNotice(const UpdateNotice&) = delete;
    UpdateNotice& operator=(const UpdateNotice&) = delete;

    void Open(const std::vector<Row>& rows);
    // Frees the icons (GL textures).
    void Close();
    bool IsOpen() const { return Opened; }

    // One frame of input, the touch in logical pixels (UiRender), both as the
    // player sees them (View, TurnDirections). True when the player has read
    // it: OK, A or B.
    bool Update(u64 down, u64 held, bool touching, float touchX, float touchY);
    void Render(UiRender& ui);

private:
    struct Item
    {
        Row Data;
        UiTexture Icon;
    };

    struct Box
    {
        float X = 0, Y = 0, W = 0, H = 0;
        bool Has(float x, float y) const { return x >= X && x < X + W && y >= Y && y < Y + H; }
    };

    // The text about the settings, from y down; returns the y below it.
    // Without ui only the layout.
    float About(UiRender* ui, float x, float y, float w);
    void DrawItems(UiRender& ui);
    float MaxScroll() const;

    UiFont& Font;
    bool Opened = false;
    // No button counts until all were up once: one may still be held from
    // starting the app.
    bool Armed = false;
    std::vector<Item> Items;
    Box Button, List; // where Render drew them, for touch
    bool Tall = false; // and in which shape
    float Scroll = 0, ScrollTarget = 0;
    int RepeatFrames = 0;
    bool TouchWasDown = false, Dragging = false;
    bool TouchStale = false; // the touch began in the other shape: ignored until it ends
    float TouchStartX = 0, TouchStartY = 0, TouchLastY = 0;
};

}

#endif

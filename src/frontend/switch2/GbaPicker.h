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

#ifndef SWITCH2_GBAPICKER_H
#define SWITCH2_GBAPICKER_H

#include <string>
#include <vector>

#include <switch/types.h>

#include "UiRender.h"

namespace Switch2
{

class UiFont;

// The list for choosing the GBA game of the GBA slot (in-game menu > GBA
// slot), over the paused game: the folders of the SD card, the zips, and
// the GBA ROMs (.gba, also in a zip), each with the title and game code
// in its header and whether a save is next to it. Controller and touch.
class GbaPicker
{
public:
    enum class Result { None, Chosen, Cancelled };

    explicit GbaPicker(UiFont& font) : Font(font) {}

    // Opens at dir (the card's root when it cannot be read), with current
    // (the ROM chosen now, may be empty) selected when it is there.
    void Open(const std::string& dir, const std::string& current);

    // The way the Switch is held (View::Turn): portrait has a shape of its
    // own. A touch that began before the turn does nothing more.
    void SetTurn(int turn);

    // One frame of input: buttons pressed and held, the touch in logical
    // pixels (UiRender), all as the player sees them (View, TurnDirections).
    Result Update(u64 down, u64 held, bool touching, float touchX, float touchY);
    void Render(UiRender& ui);

    // After Chosen: the ROM's path ("pack.zip|Game.gba" in a zip), and the
    // folder it was in, to start from next time.
    const std::string& ChosenPath() const { return Chosen; }
    const std::string& CurrentDir() const { return Dir; }

private:
    struct Item
    {
        std::string Name;
        std::string Path;
        bool IsDir = false;
        bool IsZip = false;
        // Read when first shown: the header's title and code, and the save.
        bool HaveInfo = false;
        bool IsGba = false; // the header has the GBA's fixed byte
        std::string Title, Code;
        u64 Size = 0;
        long SaveSize = -1; // -1: no .sav next to it
    };

    struct Hint
    {
        const char* Key;
        const char* Label;
        u64 Button;
        float X, Y, W, H;
    };

    // Where everything is, in logical pixels of the screen as it is held
    // now: for drawing and for touch.
    struct Shape
    {
        bool Tall = false; // portrait
        float W = 0, H = 0;
        float CardX = 0, CardY = 0, CardW = 0, CardH = 0;
        float RowsTop = 0, RowsBottom = 0;
        float FooterY = 0, FooterH = 0, HintY = 0, MessageY = 0;
        float ViewHeight() const { return RowsBottom - RowsTop; }
    };
    Shape Layout() const;

    bool OpenDir(const std::string& dir);
    bool OpenZip(const std::string& zip);
    void SetItems(std::vector<Item> items, const std::string& dir);
    void ReadInfo(Item& item);
    void Select(int index);
    Result Activate();
    Result Back();
    void HandleTouch(bool touching, float x, float y, Result& result);
    void Tap(float x, float y, Result& result);
    float MaxScroll() const;
    void DrawFooter(UiRender& ui);

    UiFont& Font;
    std::vector<Item> Items;
    std::string Dir;
    std::string Current;
    std::string Chosen;
    std::string Message;
    int Selected = 0;
    float Scroll = 0, ScrollTarget = 0;
    int Turn = 0;
    int RepeatFrames = 0;
    u64 PendingDown = 0;
    bool TouchWasDown = false, Dragging = false;
    bool TouchStale = false; // the touch began before a turn: ignored until it ends
    float TouchStartX = 0, TouchStartY = 0, TouchLastY = 0;
    std::vector<Hint> Hints;
};

}

#endif

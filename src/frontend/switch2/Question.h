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

#ifndef SWITCH2_QUESTION_H
#define SWITCH2_QUESTION_H

#include <string>

#include <switch/types.h>

#include "UiRender.h"

namespace Switch2
{

class UiFont;

// A question over a menu (reset, close, exit...): a title, a text, and two
// buttons, the one that does nothing selected at first. Without Confirm it is
// a notice, with the first button only. With Check it has a box to tick above
// them, by Y or a touch. While it is open the menu passes its input here and
// draws it last.
struct Question
{
    enum class Answer { None, No, Yes, Back }; // Back: B, a No for most

    bool Open = false;
    std::string Title, Text, Confirm;
    std::string Cancel; // empty: "Cancel"
    bool Warns = true;  // Confirm loses something: in the warning color
    const UiTexture* Picture = nullptr; // 4:3, beside the text; the caller's, while it is open
    std::string Check;  // what the box is for; empty: none
    std::string CheckNote[2]; // below it while it is ticked: what each button then does as well
    bool Checked = false;
    int Choice = 0;     // 0: Cancel (the default), 1: Confirm
    float ButtonX[2] = {}, ButtonY = 0, ButtonW = 0, ButtonH = 0; // set when drawn, for taps
    float CheckX = 0, CheckY = 0, CheckW = 0, CheckH = 0;

    bool IsNotice() const { return Confirm.empty(); }
    int Buttons() const { return IsNotice() ? 1 : 2; }
    // Left and Right choose (nav: pressed or repeated), Y ticks the box or takes
    // that back, A answers, B is Back. An answer closes it.
    Answer Update(u64 down, u64 nav);
    // Selects the button there; true when there is one (it then counts as A).
    bool Tap(float x, float y);
    // Whether the box, or what is written beside it, is there (it then counts as Y).
    bool OnCheck(float x, float y) const;
    void Render(UiRender& ui, UiFont& font);
};

}

#endif

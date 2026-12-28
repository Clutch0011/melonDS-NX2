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

#include "Question.h"

#include <algorithm>

#include <switch.h>

#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"

namespace Switch2
{

Question::Answer Question::Update(u64 down, u64 nav)
{
    if (nav & (HidNpadButton_Left | HidNpadButton_StickLLeft))
        Choice = 0;
    else if (nav & (HidNpadButton_Right | HidNpadButton_StickLRight))
        Choice = Buttons() - 1;
    if (!Check.empty() && down & HidNpadButton_Y)
        Checked = !Checked;
    if (!(down & (HidNpadButton_A | HidNpadButton_B)))
        return Answer::None;
    Open = false;
    return down & HidNpadButton_B ? Answer::Back : Choice == 1 ? Answer::Yes : Answer::No;
}

bool Question::Tap(float x, float y)
{
    for (int i = 0; i < Buttons(); i++)
    {
        if (x >= ButtonX[i] && x < ButtonX[i] + ButtonW && y >= ButtonY && y < ButtonY + ButtonH)
        {
            Choice = i;
            return true;
        }
    }
    return false;
}

bool Question::OnCheck(float x, float y) const
{
    return !Check.empty() && x >= CheckX && x < CheckX + CheckW && y >= CheckY && y < CheckY + CheckH;
}

void Question::Render(UiRender& ui, UiFont& font)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, ui.Width(), ui.Height(), 0x80000000);

    // Taller when the text needs more than its three lines (translations).
    const float w = 580;
    const float pictureW = Picture ? 192 : 0, pictureH = pictureW * 3 / 4, beside = Picture ? pictureW + 20 : 0;
    const float textH = std::max(font.WrappedHeight(w - 64 - beside, Text.c_str(), 16), pictureH);
    // The note has its room from the start: the window keeps its size.
    const float noteH = CheckNote[0].empty() && CheckNote[1].empty() ? 0 : 20;
    const float checkH = Check.empty() ? 0 : 44 + noteH;
    const float h = std::max(236.f, 70 + textH + 16 + 46 + 28) + checkH, x = (ui.Width() - w) / 2,
                y = (ui.Height() - h) / 2 - 20;
    ui.Rect(x, y, w, h, c.Panel, 20);
    font.Draw(ui, x + 32, y + 28, Title.c_str(), 22, c.Ink, FontWeight::Medium, w - 64);
    if (Picture)
        ui.Image(*Picture, x + 32, y + 70, pictureW, pictureH);
    font.DrawWrapped(ui, x + 32 + beside, y + 70, w - 64 - beside, Text.c_str(), 16, c.Dim);

    if (!Check.empty())
    {
        const float middle = y + h - 28 - 46 - 28 - noteH, chip = 26, box = 22;
        float at = x + 32;
        ui.Rect(at, middle - chip / 2, chip, chip, c.Chip, chip / 2);
        font.DrawCentered(ui, at + chip / 2, middle, 'Y', 15, c.ChipInk, FontWeight::Medium);
        at += chip + 12;
        if (Checked)
        {
            ui.Rect(at, middle - box / 2, box, box, c.Accent, 5);
            font.DrawCentered(ui, at + box / 2, middle, UiIcons::Tick, 18, c.AccentInk);
        }
        else
            ui.Outline(at, middle - box / 2, box, box, c.Dim, 5, 2);
        at += box + 10;
        at += font.Draw(ui, at, middle - 11, Check.c_str(), 16, c.Ink, FontWeight::Regular, x + w - 32 - at);
        CheckX = x + 20;
        CheckW = at + 12 - CheckX;
        CheckY = middle - 21;
        CheckH = 42;
        if (Checked && !CheckNote[Choice].empty())
            font.Draw(ui, x + 32 + chip + 12 + box + 10, middle + 15, CheckNote[Choice].c_str(), 14, c.Dim,
                      FontWeight::Regular, w - 64 - chip - 12 - box - 10);
    }

    const char* labels[2] = {Cancel.empty() ? T("Cancel") : Cancel.c_str(), Confirm.c_str()};
    // As wide as the longer label needs (translations run longer).
    const float bw = std::max({160.f, font.Measure(labels[0], 17, FontWeight::Medium) + 40,
                               font.Measure(labels[1], 17, FontWeight::Medium) + 40}),
                bh = 46, by = y + h - 28 - bh;
    ButtonW = bw;
    ButtonH = bh;
    ButtonY = by;
    for (int i = 0; i < Buttons(); i++)
    {
        const float bx = x + w - 32 - bw - (Buttons() - 1 - i) * (bw + 16);
        ButtonX[i] = bx;
        const bool sel = Choice == i;
        ui.Rect(bx, by, bw, bh, sel ? c.Chip : c.Active, bh / 2);
        if (sel)
            ui.Outline(bx - 3, by - 3, bw + 6, bh + 6, c.Accent, bh / 2 + 3, 3);
        const float lw = font.Measure(labels[i], 17, FontWeight::Medium);
        font.Draw(ui, bx + (bw - lw) / 2, by + 12, labels[i], 17, sel ? c.ChipInk : (i == 1 && Warns ? c.Warn : c.Ink),
                  FontWeight::Medium);
    }
}

}

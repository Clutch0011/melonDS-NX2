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

#include "UnlockCard.h"

#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"

#include <algorithm>
#include <math.h>

namespace Switch2
{

namespace
{

// Logical pixels.
constexpr float kMargin = 24, kPad = 14, kPicture = 64, kTick = 44;
constexpr float kTextMax = 520;
constexpr float kSmall = 15, kTitle = 20;

}

void UnlockCard::Show(const Achievements::Message& message)
{
    Clear();
    Message = message;
}

void UnlockCard::Clear()
{
    UiRender::DeleteTexture(Picture);
    Message = {};
}

void UnlockCard::Draw(UiRender& ui, UiFont& font, float alpha)
{
    if (!Shown())
        return;
    if (!Picture.Id && Message.Badge && Message.Badge->Ready)
        Picture = UiRender::CreateTexture(Message.Badge->Width, Message.Badge->Height, Message.Badge->Pixels.data(), false);

    const Palette& c = Theme::Colors();
    auto fade = [&](u32 color) { return ((u32)(((color >> 24) & 0xFF) * alpha) << 24) | (color & 0xFFFFFF); };
    font.SetScale(ui.Scale());

    // A long title has two lines, or three.
    const std::string small = std::string(T("Achievement unlocked")) + " \xC2\xB7 " + Message.Points;
    const float most = std::min(kTextMax, ui.Width() - 2 * kMargin - kPicture - 3 * kPad - 8);
    const float textW = std::min(most, ceilf(std::max(font.Measure(small.c_str(), kSmall, FontWeight::Medium),
                                                      font.Measure(Message.Text.c_str(), kTitle, FontWeight::Medium))) + 1);
    const float titleH = font.WrappedHeight(textW, Message.Text.c_str(), kTitle, FontWeight::Medium);
    const float textH = 24 + titleH;
    const float w = kPicture + 3 * kPad + textW + 8, h = std::max(kPicture, textH) + 2 * kPad;
    const float x = ui.Width() - kMargin - w, y = kMargin;

    ui.Rect(x, y, w, h, fade(c.Panel & 0xF0FFFFFF), 18);
    const float px = x + kPad, py = y + (h - kPicture) / 2;
    if (Picture.Id)
        ui.Image(Picture, px, py, kPicture, kPicture, fade(0xFFFFFFFF));
    else
    {
        const float mx = px + kPicture / 2, my = py + kPicture / 2;
        ui.Rect(mx - kTick / 2, my - kTick / 2, kTick, kTick, fade(c.Done), kTick / 2);
        font.DrawCentered(ui, mx, my, UiIcons::Tick, 34, fade(c.AccentInk));
    }
    const float tx = px + kPicture + kPad, ty = y + (h - textH) / 2;
    font.Draw(ui, tx, ty, small.c_str(), kSmall, fade(c.Done), FontWeight::Medium, textW);
    font.DrawWrapped(ui, tx, ty + 24, textW, Message.Text.c_str(), kTitle, fade(c.Ink), FontWeight::Medium);
}

}

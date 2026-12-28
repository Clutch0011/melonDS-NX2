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

#include "ProgressTags.h"

#include "Theme.h"
#include "UiFont.h"

#include <algorithm>
#include <math.h>

namespace Switch2
{

namespace
{

// Logical pixels.
constexpr float kMargin = 24, kGap = 8;
constexpr float kIcon = 40;                              // of those under way
constexpr size_t kMost = 6;                              // of them shown
constexpr float kBoxH = 56, kPad = 8, kPicture = 40;     // of the one that moved
constexpr float kText = 18, kBarH = 4, kBarMin = 76;

constexpr float kFadeIn = 0.2f, kFadeOut = 0.3f, kMove = 0.15f; // seconds
constexpr float kIconAlpha = 0.85f; // the game is under them all the time

u32 Fade(u32 color, float alpha)
{
    return ((u32)(((color >> 24) & 0xFF) * alpha) << 24) | (color & 0xFFFFFF);
}

}

void ProgressTags::Drop(Tag& tag)
{
    UiRender::DeleteTexture(tag.Picture);
    tag = Tag();
}

void ProgressTags::Clear()
{
    for (Tag& tag : UnderWay)
        Drop(tag);
    UnderWay.clear();
    Drop(Moved);
    TextW = Raise = 0;
    LastMS = 0;
}

void ProgressTags::SetBadge(Tag& tag, const Achievements::Indicator& what)
{
    if (tag.PictureOf && tag.PictureOf != what.Badge)
    {
        UiRender::DeleteTexture(tag.Picture);
        tag.PictureOf = nullptr;
    }
    tag.What = what;
}

void ProgressTags::Update(const Achievements::Indicators& now, u64 nowMS)
{
    Elapsed = LastMS ? std::min<u64>(nowMS - LastMS, 100) / 1000.f : 0;
    LastMS = nowMS;
    auto step = [&](Tag& tag) {
        tag.Alpha = std::clamp(tag.Alpha + (tag.Here ? Elapsed / kFadeIn : -Elapsed / kFadeOut), 0.f, 1.f);
        return tag.Here || tag.Alpha > 0;
    };

    for (Tag& tag : UnderWay)
        tag.Here = false;
    for (const Achievements::Indicator& what : now.UnderWay)
    {
        auto at = std::find_if(UnderWay.begin(), UnderWay.end(), [&](const Tag& t) { return t.What.ID == what.ID; });
        if (at == UnderWay.end())
            at = UnderWay.insert(UnderWay.end(), Tag());
        SetBadge(*at, what);
        at->Here = true;
    }
    for (size_t i = 0; i < UnderWay.size();)
    {
        if (step(UnderWay[i]))
        {
            i++;
            continue;
        }
        Drop(UnderWay[i]);
        UnderWay.erase(UnderWay.begin() + i);
    }

    Moved.Here = now.Moved.ID != 0;
    if (Moved.Here)
    {
        if (Moved.What.ID != now.Moved.ID)
            TextW = 0;
        SetBadge(Moved, now.Moved);
    }
    if (!step(Moved))
    {
        Drop(Moved);
        TextW = 0;
    }
}

// Until it has come, and without one, an empty frame.
void ProgressTags::DrawPicture(UiRender& ui, Tag& tag, float x, float y, float size, float alpha)
{
    const Palette& c = Theme::Colors();
    const auto& badge = tag.What.Badge;
    if (!tag.Picture.Id && badge && badge->Ready)
    {
        tag.Picture = UiRender::CreateTexture(badge->Width, badge->Height, badge->Pixels.data(), false);
        tag.PictureOf = badge;
    }
    if (tag.Picture.Id)
    {
        ui.Image(tag.Picture, x, y, size, size, Fade(0xFFFFFFFF, alpha));
        return;
    }
    ui.Rect(x, y, size, size, Fade(c.Panel, alpha), 8);
    ui.Outline(x, y, size, size, Fade(c.Done, alpha), 8, 2);
    ui.Rect(x + size / 2 - 4, y + size / 2 - 4, 8, 8, Fade(c.Done, alpha), 4);
}

void ProgressTags::Draw(UiRender& ui, UiFont& font)
{
    const Palette& c = Theme::Colors();
    const float right = ui.Width() - kMargin, bottom = ui.Height() - kMargin;

    // The oldest at the right; one that ends lets the others close up.
    float x = right;
    for (size_t i = 0; i < std::min(UnderWay.size(), kMost); i++)
    {
        Tag& tag = UnderWay[i];
        DrawPicture(ui, tag, x - kIcon, bottom - kIcon, kIcon, tag.Alpha * kIconAlpha);
        x -= (kIcon + kGap) * (tag.Here ? 1 : tag.Alpha);
    }

    const float raise = UnderWay.empty() ? 0 : kIcon + kGap;
    if (Moved.Alpha <= 0)
    {
        Raise = raise;
        return;
    }
    const float move = (kIcon + kGap) * Elapsed / kMove;
    Raise = Raise < raise ? std::min(raise, Raise + move) : std::max(raise, Raise - move);

    font.SetScale(ui.Scale());
    const std::string& text = Moved.What.Progress;
    TextW = std::max({TextW, kBarMin, ceilf(font.Measure(text.c_str(), kText, FontWeight::Medium)) + 1});
    const float w = kPicture + 3 * kPad + TextW + 6, y = bottom - Raise - kBoxH;
    ui.Rect(right - w, y, w, kBoxH, Fade(c.Panel & 0xF0FFFFFF, Moved.Alpha), 14);
    DrawPicture(ui, Moved, right - w + kPad, y + kPad, kPicture, Moved.Alpha);
    const float tx = right - w + 2 * kPad + kPicture;
    font.Draw(ui, tx, y + 10, text.c_str(), kText, Fade(c.Ink, Moved.Alpha), FontWeight::Medium);
    const float by = y + kBoxH - 14, done = TextW * std::clamp(Moved.What.Percent / 100.f, 0.f, 1.f);
    ui.Rect(tx, by, TextW, kBarH, Fade(c.Line, Moved.Alpha), kBarH / 2);
    if (done > 0)
        ui.Rect(tx, by, std::max(done, kBarH), kBarH, Fade(c.Done, Moved.Alpha), kBarH / 2);
}

}

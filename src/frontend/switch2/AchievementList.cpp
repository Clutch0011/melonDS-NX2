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

#include "AchievementList.h"

#include <algorithm>
#include <cmath>

#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// An achievement: its picture, then the title and the description, then its
// points; the row's height goes with the text. An unlocked one has the tick
// at its picture's corner. A locked one's picture is gray, as on the site; it
// is made from the one in colors, so that the card needs only that. Until the
// picture is there, and when it does not come, the mark alone in its place.
constexpr float kHeaderH = 40, kGap = 6, kPad = 10, kMark = 26, kPicture = 48, kTextX = 74, kTick = 20;
constexpr int kNewPictures = 6; // a frame, at most
constexpr float kTitle = 17, kText = 14;

}

void AchievementList::Set(Achievements::List list, bool keep)
{
    Rows.clear(); // they point into the old list
    Ach = std::move(list);
    if (!keep)
    {
        Sel = 0;
        Scroll = ScrollTarget = 0;
    }
    std::set<std::string> pictures;
    for (const Achievements::Section& section : Ach.Sections)
        for (const Achievements::Item& item : section.Items)
            pictures.insert(PictureKey(item));
    DropPictures(pictures);
    Build();
    Select(Sel);
    if (keep)
        Scroll = std::clamp(Scroll, 0.f, MaxScroll());
}

std::string AchievementList::Note() const
{
    using State = Achievements::GameState;
    switch (Ach.State)
    {
    case State::LoggedOut:
        return T("Achievements need an account at RetroAchievements: log in under Settings > RetroAchievements in the "
                 "main menu.");
    case State::Off:
        return T("Achievements are off. Switch them on under Settings > RetroAchievements in the main menu.");
    case State::Loading:
        return T("Loading this game's achievements\xE2\x80\xA6");
    case State::Waiting:
        return T("No connection to RetroAchievements; trying again");
    case State::Ready:
        return TF("%s has no achievements yet", Ach.Game.c_str());
    case State::OtherVersion:
        return T("RetroAchievements does not support this version of the game. Another region's version may work: the "
                 "game's page on retroachievements.org shows which ones do.");
    default:
        return T("RetroAchievements does not know this ROM. It knows a game by what is in its file, so that a "
                 "patched ROM or another version of the game may be unknown.");
    }
}

std::string AchievementList::Summary() const
{
    return TF("%u of %u unlocked \xC2\xB7 %u of %u points", Ach.Unlocked, Ach.Count, Ach.PointsUnlocked, Ach.Points);
}

void AchievementList::Fit(float width, float scale)
{
    if (Width == width && (!scale || Scale == scale))
        return;
    Width = width;
    if (scale)
        Scale = scale;
    Build();
}

void AchievementList::SetView(float height)
{
    if (View == height && !Rebuilt)
        return;
    View = height;
    Rebuilt = false;
    KeepVisible();
}

void AchievementList::Build()
{
    Rows.clear();
    Rebuilt = true;
    if (!Usable() || Width <= 0)
        return;
    float y = 0;
    for (const Achievements::Section& section : Ach.Sections)
    {
        Row header;
        header.Header = &section;
        header.Y = Rows.empty() ? 0 : y + 6;
        header.H = kHeaderH;
        y = header.Y + header.H;
        Rows.push_back(std::move(header));
        for (const Achievements::Item& item : section.Items)
        {
            Row row;
            row.Item = &item;
            row.Points = Achievements::PointsText(item.Points);
            row.Side = item.Unlocked ? FormatWhen(item.UnlockedAt) : item.Progress;
            const float side = std::max(Font.Measure(row.Points.c_str(), kText),
                                        Font.Measure(row.Side.c_str(), kText, FontWeight::Medium));
            row.TextW = Width - kTextX - 20 - side - 16;
            float h = Font.WrappedHeight(row.TextW, item.Title.c_str(), kTitle, FontWeight::Medium);
            if (!item.Description.empty())
                h += 2 + Font.WrappedHeight(row.TextW, item.Description.c_str(), kText);
            row.Y = y;
            row.H = 2 * kPad + std::max(h, kPicture);
            y += row.H + kGap;
            Rows.push_back(std::move(row));
        }
    }
}

float AchievementList::MaxScroll() const
{
    return std::max(0.f, ContentHeight() - View);
}

void AchievementList::Select(int row)
{
    if (Rows.empty())
        return;
    row = std::clamp(row, 0, (int)Rows.size() - 1);
    Sel = Rows[row].Header ? row + 1 : row; // a heading has at least one
    KeepVisible();
}

void AchievementList::Move(int by)
{
    if (by > 0)
        Select(Sel + 1);
    else if (Sel > 1) // the top of the list shows its heading
        Select(Rows[Sel - 1].Header ? Sel - 2 : Sel - 1);
}

void AchievementList::MovePage(int by)
{
    if (Rows.empty())
        return;
    // As far as the list shows, and at least one row.
    const float from = Rows[Sel].Y;
    int row = Sel + by;
    while (row + by >= 0 && row + by < (int)Rows.size() && fabsf(Rows[row + by].Y - from) < View - Rows[row + by].H)
        row += by;
    Select(row);
}

bool AchievementList::SelectAt(float y)
{
    if (y < 0 || y >= View)
        return false;
    y += Scroll;
    for (int i = 0; i < (int)Rows.size(); i++)
    {
        if (Rows[i].Item && y >= Rows[i].Y && y < Rows[i].Y + Rows[i].H)
        {
            Select(i);
            return true;
        }
    }
    return false;
}

void AchievementList::KeepVisible()
{
    if (Sel < 0 || Sel >= (int)Rows.size())
        return;
    // With the heading above its first one.
    const float top = Rows[Sel > 0 && Rows[Sel - 1].Header ? Sel - 1 : Sel].Y, bottom = Rows[Sel].Y + Rows[Sel].H;
    ScrollTarget = std::max(std::min(ScrollTarget, top), bottom - View);
    ScrollTarget = std::clamp(ScrollTarget, 0.f, MaxScroll());
}

void AchievementList::DropPictures(const std::set<std::string>& keep)
{
    for (auto it = Textures.begin(); it != Textures.end();)
    {
        if (keep.count(it->first))
        {
            ++it;
            continue;
        }
        UiRender::DeleteTexture(it->second);
        it = Textures.erase(it);
    }
}

const UiTexture* AchievementList::PictureOf(const Achievements::Item& item, int& budget)
{
    const std::string key = PictureKey(item);
    if (const auto it = Textures.find(key); it != Textures.end())
        return &it->second;
    if (!From || item.Url.empty() || budget <= 0)
        return nullptr;
    const std::shared_ptr<const Badges::Picture> picture = From(item.Url);
    if (!picture || !picture->Ready)
        return nullptr;
    budget--;
    std::vector<u8> gray;
    if (!item.Unlocked)
    {
        gray = picture->Pixels;
        for (size_t i = 0; i + 3 < gray.size(); i += 4)
            gray[i] = gray[i + 1] = gray[i + 2] = (u8)((gray[i] * 77 + gray[i + 1] * 150 + gray[i + 2] * 29) >> 8);
    }
    const UiTexture texture = UiRender::CreateTexture(
        picture->Width, picture->Height, item.Unlocked ? picture->Pixels.data() : gray.data(), false);
    if (!texture.Id)
        return nullptr;
    return &(Textures[key] = texture);
}

void AchievementList::Render(UiRender& ui, float x, float y, bool focused)
{
    int budget = kNewPictures;
    const Palette& c = Theme::Colors();
    const float right = x + Width - 20;
    ui.PushClip(x - 16, y - 6, Width + 32, View + 12);
    for (int i = 0; i < (int)Rows.size(); i++)
    {
        const Row& r = Rows[i];
        const float ry = y + r.Y - Scroll;
        if (ry + r.H < y - 6)
            continue;
        if (ry > y + View + 6)
            break;
        if (r.Header)
        {
            std::string name = T(r.Header->Name);
            if (!r.Header->Set.empty())
                name = r.Header->Set + " \xC2\xB7 " + name;
            name += " (" + std::to_string(r.Header->Items.size()) + ")";
            Font.Draw(ui, x + 8, ry + 12, name.c_str(), 15, c.Dim, FontWeight::Medium, Width - 16);
            continue;
        }
        if (focused && i == Sel)
        {
            ui.Rect(x, ry, Width, r.H, c.Selection, 12);
            ui.Outline(x - 3, ry - 3, Width + 6, r.H + 6, c.Accent, 15, 3);
        }
        const float px = x + 12, py = ry + (r.H - kPicture) / 2;
        const UiTexture* picture = PictureOf(*r.Item, budget);
        if (picture)
            ui.Image(*picture, px, py, kPicture, kPicture, r.Item->Unlocked ? 0xFFFFFFFF : 0xA0FFFFFF);
        // The mark, or in the picture's lower right corner the tick alone.
        const float side = picture ? kTick : kMark;
        const float mx = px + (picture ? kPicture - side + 5 : (kPicture - side) / 2);
        const float my = py + (picture ? kPicture - side + 5 : (kPicture - side) / 2);
        if (r.Item->Unlocked)
        {
            ui.Rect(mx, my, side, side, c.Done, side / 2);
            Font.DrawCentered(ui, mx + side / 2, my + side / 2, UiIcons::Tick, picture ? 15 : 20, c.AccentInk);
        }
        else if (!picture)
            ui.Outline(mx, my, side, side, c.Faint, side / 2, 2);
        const float ty = Font.DrawWrapped(ui, x + kTextX, ry + kPad, r.TextW, r.Item->Title.c_str(), kTitle, c.Ink,
                                          FontWeight::Medium);
        if (!r.Item->Description.empty())
            Font.DrawWrapped(ui, x + kTextX, ty + 2, r.TextW, r.Item->Description.c_str(), kText, c.Dim);
        Font.Draw(ui, right - Font.Measure(r.Points.c_str(), kText), ry + kPad + 3, r.Points.c_str(), kText, c.Dim);
        if (!r.Side.empty())
            Font.Draw(ui, right - Font.Measure(r.Side.c_str(), kText, FontWeight::Medium), ty + 2, r.Side.c_str(), kText,
                      r.Item->Unlocked ? c.Dim : c.Accent, FontWeight::Medium);
    }
    ui.PopClip();
}

}

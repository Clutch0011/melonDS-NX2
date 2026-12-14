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

#include "UpdateNotice.h"

#include <algorithm>
#include <math.h>

#include <switch.h>

#include "Config.h"
#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiSound.h"

namespace Switch2
{

namespace
{

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;

// Logical pixels. With moved settings the window has two columns, the text
// and the list; in portrait it is as wide as the screen allows, and the list
// is below the text.
constexpr float kAboutW = 520, kListW = 520, kPad = 36, kColumnGap = 40;
constexpr float kHeadH = 92, kButtonH = 46, kFootH = kButtonH + 28 + 20;
constexpr float kMinBodyH = 300, kMaxBodyH = 520;
constexpr float kTallMargin = 16, kTallGap = 20;
constexpr float kRowH = 60;
constexpr int kRepeatDelay = 15, kRepeatRate = 5;
constexpr float kDragThreshold = 12;

// The settings the text is about, each by its name in Settings > Display. In
// the text, {} and [] mark what is new and where it is (UiFont::Marks).
struct Topic
{
    SettingId Id;
    const char* Text;
};
const Topic kTopics[] = {
    {SettingId::AutoRotate, "{New}: the game turns as you turn the Switch. On by default; it is the first row of "
                            "[Settings > Display] and of [In-game menu > Display]."},
    {SettingId::SwitchPosition, "How you hold the Switch, for when Auto-rotate is off. This was Rotation; now the game "
                                "list, the menus and the messages turn too."},
    {SettingId::GameRotation, "Turns the DS screens only, for games played with the DS held sideways."},
    {SettingId::ScreenLayout, "Natural and Vertical are now one: Stacked. In portrait the screens are always stacked; "
                              "Side by side and Hybrid are for landscape."},
    {SettingId::RotateButtons, "Turned the buttons the wrong way at 90\xC2\xB0 and 270\xC2\xB0. This is fixed."},
};

}

void UpdateNotice::Open(const std::vector<Row>& rows)
{
    Close();
    for (const Row& row : rows)
    {
        Item item;
        item.Data = row;
        if (row.Icon)
            item.Icon = UiRender::CreateTexture(32, 32, row.Icon, true);
        item.Data.Icon = nullptr; // the caller's; the texture has it now
        Items.push_back(std::move(item));
    }
    Opened = true;
    Armed = false;
    Button = List = Box();
    Scroll = ScrollTarget = 0;
    RepeatFrames = 0;
    TouchWasDown = Dragging = TouchStale = false;
}

void UpdateNotice::Close()
{
    for (Item& item : Items)
        UiRender::DeleteTexture(item.Icon);
    Items.clear();
    Opened = false;
}

float UpdateNotice::MaxScroll() const
{
    return std::max(0.f, Items.size() * kRowH - List.H);
}

bool UpdateNotice::Update(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    if (!Armed)
    {
        Armed = !held && !touching;
        return false;
    }

    bool close = down & (HidNpadButton_A | HidNpadButton_B);
    if (TouchStale)
    {
        TouchStale = touching;
        touching = false;
        Dragging = true; // not a tap
    }
    if (touching && !TouchWasDown)
    {
        TouchStartX = touchX;
        TouchStartY = TouchLastY = touchY;
        Dragging = false;
    }
    else if (touching)
    {
        if (List.Has(TouchStartX, TouchStartY) && fabsf(touchY - TouchStartY) > kDragThreshold)
            Dragging = true;
        if (Dragging)
            Scroll = ScrollTarget = std::clamp(Scroll - (touchY - TouchLastY), 0.f, MaxScroll());
        TouchLastY = touchY;
    }
    else if (TouchWasDown && !Dragging && Button.Has(TouchStartX, TouchStartY))
        close = true;
    TouchWasDown = touching;

    u64 nav = down & (kUp | kDown);
    if (nav)
        RepeatFrames = 0;
    else if (held & (kUp | kDown))
    {
        RepeatFrames++;
        if (RepeatFrames >= kRepeatDelay && (RepeatFrames - kRepeatDelay) % kRepeatRate == 0)
            nav = held & (kUp | kDown);
    }
    const float before = ScrollTarget;
    if (nav)
        ScrollTarget = std::clamp(ScrollTarget + (nav & kUp ? -kRowH : kRowH), 0.f, MaxScroll());
    const float d = ScrollTarget - Scroll;
    Scroll = fabsf(d) < 0.5f ? ScrollTarget : Scroll + d * 0.35f;

    if (close || ScrollTarget != before)
        UiSound::Click();
    return close;
}

float UpdateNotice::About(UiRender* ui, float x, float y, float w)
{
    const Palette& c = Theme::Colors();
    const UiFont::Marks marks = {c.Path, c.New};
    for (const Topic& topic : kTopics)
    {
        const char* text = T(topic.Text);
        if (ui)
        {
            Font.Draw(*ui, x, y, T(Setting(topic.Id).Name), 17, c.Accent, FontWeight::Medium, w);
            Font.DrawWrapped(*ui, x, y + 25, w, text, 15, c.Ink, FontWeight::Regular, &marks);
        }
        y += 25 + Font.WrappedHeight(w, text, 15, FontWeight::Regular, &marks) + 14;
    }
    return y - 14;
}

void UpdateNotice::DrawItems(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.PushClip(List.X, List.Y, List.W, List.H);
    for (size_t i = 0; i < Items.size(); i++)
    {
        const Item& item = Items[i];
        const float y = List.Y + i * kRowH - Scroll;
        if (y + kRowH <= List.Y || y >= List.Y + List.H)
            continue;
        if (i)
            ui.Rect(List.X, y, List.W - 14, 1, c.Line);
        float x = List.X;
        if (item.Icon.Id)
        {
            ui.Rect(x, y + 10, 40, 40, c.IconTile, 8);
            ui.Image(item.Icon, x + 4, y + 14, 32, 32);
            x += 52;
        }
        const float w = List.X + List.W - 14 - x;
        Font.Draw(ui, x, y + 9, item.Data.Title.c_str(), 16, c.Ink, FontWeight::Medium, w);
        const std::string change = TF("Rotation %d\xC2\xB0", item.Data.Degrees) + " \xE2\x86\x92 " +
                                   Setting(SettingId::SwitchPosition).Label(item.Data.Position);
        Font.Draw(ui, x, y + 32, change.c_str(), 14, c.Dim, FontWeight::Regular, w);
    }
    ui.PopClip();

    const float content = Items.size() * kRowH;
    if (content > List.H + 0.5f) // in portrait the window is made to fit the list
    {
        const float barH = std::max(30.f, List.H * List.H / content);
        const float barY = List.Y + (List.H - barH) * (Scroll / (content - List.H));
        ui.Rect(List.X + List.W - 4, List.Y, 4, List.H, c.Line, 2);
        ui.Rect(List.X + List.W - 4, barY, 4, barH, c.Dim, 2);
    }
}

void UpdateNotice::Render(UiRender& ui)
{
    if (!Opened)
        return;
    Font.SetScale(ui.Scale());
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, ui.Width(), ui.Height(), 0xA0000000);

    const bool tall = ui.Width() < ui.Height();
    if (tall != Tall)
    {
        Tall = tall;
        TouchStale = TouchWasDown;
    }

    const bool two = !Items.empty();
    const char* none = T("None of your settings had to be changed.");
    const char* moved = T("These had a rotation. The picture stays turned as it was, and Auto-rotate has been set to "
                          "off; turn it on in their settings if you like.");
    const float aboutW = tall ? ui.Width() - 2 * kTallMargin - 2 * kPad : kAboutW;
    const float listW = tall ? aboutW : kListW;
    const float aboutH = About(nullptr, 0, 0, aboutW) + (two ? 0 : 18 + Font.WrappedHeight(aboutW, none, 15));
    float bodyH = aboutH;
    if (two && tall)
    {
        // As long as the list, as far as the screen goes.
        const float most = ui.Height() - 2 * kTallMargin - kHeadH - kFootH;
        bodyH = std::min(aboutH + 2 * kTallGap + 25 + Font.WrappedHeight(listW, moved, 15) + 10 + Items.size() * kRowH,
                         most);
    }
    else if (two)
        bodyH = std::clamp(aboutH, kMinBodyH, kMaxBodyH);
    const float w = 2 * kPad + aboutW + (two && !tall ? kColumnGap + listW : 0);
    const float h = kHeadH + bodyH + kFootH;
    const float x = (ui.Width() - w) / 2, y = (ui.Height() - h) / 2;
    ui.Rect(x, y, w, h, c.Panel, 20);
    Font.Draw(ui, x + kPad, y + 24, T("Settings change notice"), 14, c.Dim);
    Font.Draw(ui, x + kPad, y + 44, T("Screen rotation has changed"), 24, c.Ink, FontWeight::Medium, w - 2 * kPad);

    const float top = y + kHeadH;
    const float below = About(&ui, x + kPad, top, aboutW);
    if (two)
    {
        const float lx = tall ? x + kPad : x + kPad + aboutW + kColumnGap;
        const float ltop = tall ? below + 2 * kTallGap : top;
        if (tall)
            ui.Rect(lx, below + kTallGap, listW, 1, c.Line);
        else
            ui.Rect(lx - kColumnGap / 2, top, 1, bodyH, c.Line);
        Font.Draw(ui, lx, ltop, T("Settings that were moved"), 17, c.Accent, FontWeight::Medium, listW);
        const float ly = Font.DrawWrapped(ui, lx, ltop + 25, listW, moved, 15, c.Ink) + 10;
        List = {lx, ly, listW, top + bodyH - ly};
        Scroll = std::min(Scroll, MaxScroll());
        ScrollTarget = std::min(ScrollTarget, MaxScroll());
        DrawItems(ui);
    }
    else
        Font.DrawWrapped(ui, x + kPad, below + 18, aboutW, none, 15, c.Dim);

    const char* ok = T("OK");
    const float okW = Font.Measure(ok, 17, FontWeight::Medium);
    const float bw = std::max(160.f, okW + 60);
    Button = {x + w - kPad - bw, y + h - 28 - kButtonH, bw, kButtonH};
    ui.Rect(Button.X, Button.Y, Button.W, Button.H, c.Chip, kButtonH / 2);
    ui.Outline(Button.X - 3, Button.Y - 3, Button.W + 6, Button.H + 6, c.Accent, kButtonH / 2 + 3, 3);
    Font.Draw(ui, Button.X + (bw - okW) / 2, Button.Y + 12, ok, 17, c.ChipInk, FontWeight::Medium);
}

}

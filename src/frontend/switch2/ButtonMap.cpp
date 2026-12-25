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

#include "ButtonMap.h"

#include <algorithm>
#include <math.h>
#include <string>
#include <vector>

#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"
#include "UiRender.h"

namespace Switch2
{
namespace ButtonMap
{

namespace
{

// The Joy-Cons are dark in both themes.
constexpr u32 kBody = 0xFF39383D;
constexpr u32 kShoulder = 0xFF4A484F;
constexpr u32 kSide = 0xFF8A8790; // SL and SR
constexpr u32 kKey = 0xFF19181B;
constexpr u32 kKeyEdge = 0xFF5A585F;
constexpr u32 kKeyInk = 0xFFF3EEEE;
constexpr u32 kMark = 0xFFB9B6BD;  // + and -
constexpr u32 kUnused = 0xFF2A292D; // Capture, HOME and C, which cannot be set

// The measures of a Joy-Con are in units of 1/335 of its height.
constexpr float kUnits = 335;
constexpr float kWidth = 0.325f; // of its height

// The Guitar Grip's four buttons, from Bind::GuitarGreen.
constexpr u32 kGripColors[] = {0xFF56B863, 0xFFE5534B, 0xFFD9A21B, 0xFF4B94E0};

struct ButtonIcon
{
    u64 Button;
    u32 Icon;
};
// In the order in which ButtonsLabel names them.
const ButtonIcon kIcons[] = {
    {Button::ZL, UiIcons::ZL}, {Button::ZR, UiIcons::ZR}, {Button::L, UiIcons::L}, {Button::R, UiIcons::R},
    {Button::A, UiIcons::A}, {Button::B, UiIcons::B}, {Button::X, UiIcons::X}, {Button::Y, UiIcons::Y},
    {Button::Plus, UiIcons::Plus}, {Button::Minus, UiIcons::Minus},
    {Button::StickL, UiIcons::StickLPress}, {Button::StickR, UiIcons::StickRPress},
    {Button::Up, UiIcons::Up}, {Button::Down, UiIcons::Down},
    {Button::Left, UiIcons::Left}, {Button::Right, UiIcons::Right},
    {Button::StickLUp, UiIcons::StickLUp}, {Button::StickLDown, UiIcons::StickLDown},
    {Button::StickLLeft, UiIcons::StickLLeft}, {Button::StickLRight, UiIcons::StickLRight},
    {Button::StickRUp, UiIcons::StickRUp}, {Button::StickRDown, UiIcons::StickRDown},
    {Button::StickRLeft, UiIcons::StickRLeft}, {Button::StickRRight, UiIcons::StickRRight},
    {Button::LeftSL, UiIcons::SL}, {Button::LeftSR, UiIcons::SR},
    {Button::RightSL, UiIcons::SL}, {Button::RightSR, UiIcons::SR},
};
constexpr u64 kSideButtons = Button::LeftSL | Button::LeftSR | Button::RightSL | Button::RightSR;

u32 IconOf(u64 button)
{
    for (const ButtonIcon& b : kIcons)
        if (b.Button == button)
            return b.Icon;
    return UiIcons::A;
}

// Four buttons that belong together, up, down, left and right (or the X, B,
// Y and A of those places), with the DS keys that make them one line.
struct Group
{
    u64 Buttons[4];
    Bind Keys[4];
    u32 Icon;
    const char* Name; // English
    int Order[4];     // of their lines, when they have one each
    u64 All() const { return Buttons[0] | Buttons[1] | Buttons[2] | Buttons[3]; }
};
const Group kStickL = {{Button::StickLUp, Button::StickLDown, Button::StickLLeft, Button::StickLRight},
                       {Bind::DSUp, Bind::DSDown, Bind::DSLeft, Bind::DSRight}, UiIcons::StickL, "DS D-pad", {0, 1, 2, 3}};
const Group kStickR = {{Button::StickRUp, Button::StickRDown, Button::StickRLeft, Button::StickRRight},
                       {Bind::DSUp, Bind::DSDown, Bind::DSLeft, Bind::DSRight}, UiIcons::StickR, "DS D-pad", {0, 1, 2, 3}};
const Group kDirections = {{Button::Up, Button::Down, Button::Left, Button::Right},
                           {Bind::DSUp, Bind::DSDown, Bind::DSLeft, Bind::DSRight}, UiIcons::Directions, "",
                           {0, 1, 2, 3}}; // never one line
const Group kFaces = {{Button::X, Button::B, Button::Y, Button::A},
                      {Bind::DSX, Bind::DSB, Bind::DSY, Bind::DSA}, UiIcons::Faces, "", {3, 1, 0, 2}}; // never one line

bool IsGrip(Bind b)
{
    return b >= Bind::GuitarGreen && b <= Bind::GuitarBlue;
}

u32 GripColor(Bind b)
{
    return kGripColors[(int)b - (int)Bind::GuitarGreen];
}

// What the pictures show the buttons do: with the Guitar Grip in the GBA
// slot its buttons do not reach the DS, without it they are not the grip's.
BindValues InGame(BindValues binds, Grip grip)
{
    u64 own = 0;
    for (int i = (int)Bind::GuitarGreen; i <= (int)Bind::GuitarBlue; i++)
    {
        own |= binds[i];
        if (grip != Grip::In)
            binds[i] = 0;
    }
    if (grip == Grip::In)
        for (int i = 0; i < kDSKeyCount; i++)
            binds[i] &= ~own;
    return binds;
}

// The color of the grip's button that one of these is; 0 for none.
u32 GripOn(const BindValues& binds, u64 buttons)
{
    for (int i = (int)Bind::GuitarGreen; i <= (int)Bind::GuitarBlue; i++)
        if (binds[i] & buttons)
            return GripColor((Bind)i);
    return 0;
}

// What one button does.
struct Use
{
    // Alone: its hotkeys first (the DS does not get the button then), the
    // DS keys, and the Guitar Grip's buttons.
    std::vector<Bind> Alone;
    bool Combined = false; // part of a hotkey of several buttons
    bool None() const { return Alone.empty() && !Combined; }
};

Use UseOf(const BindValues& binds, u64 button)
{
    Use use;
    for (int kind = 0; kind < 3; kind++)
        for (int i = 0; i < (int)Bind::Count; i++)
        {
            const Bind b = (Bind)i;
            const u64 mask = binds[i];
            if (!(mask & button) || (Binding(b).Hotkey ? 0 : IsGrip(b) ? 2 : 1) != kind)
                continue;
            if (kind == 0 && mask != button)
                use.Combined = true;
            else
                use.Alone.push_back(b);
        }
    return use;
}

// The hotkeys of several buttons, as the settings list them.
std::vector<Bind> Combos(const BindValues& binds)
{
    std::vector<Bind> out;
    for (Bind b : BindingRows())
    {
        const u64 mask = binds[(size_t)b];
        if (Binding(b).Hotkey && (mask & (mask - 1)))
            out.push_back(b);
    }
    return out;
}

// A line next to a Joy-Con: a button, or a Group as one.
struct Line
{
    u32 Icon;
    u64 Buttons;
    std::string Text;
    std::string Note;
    bool Used = true;
    // A group that is the Guitar Grip's: the colors of its left, upper, right
    // and lower button, and what shows those.
    bool Grip = false;
    u32 Colors[4] = {}, Shown[4] = {};
};

Line LineOf(const BindValues& binds, u64 button, const SettingValues* values)
{
    const Use use = UseOf(binds, button);
    Line line = {IconOf(button), button};
    for (Bind b : use.Alone)
    {
        line.Text += line.Text.empty() ? "" : " \xC2\xB7 ";
        line.Text += T(Binding(b).Name);
        if (b == Bind::FastForward && values)
            line.Note = Setting(SettingId::FastForwardMode).Label((*values)[(size_t)SettingId::FastForwardMode]);
    }
    if (use.Alone.empty() && use.Combined)
    {
        line.Text = T("Combo key");
        line.Note = T("for the hotkeys below");
    }
    else if (use.None())
    {
        line.Text = T("None");
        line.Used = false;
    }
    return line;
}

// A group as one line if it is the DS's keys, the Guitar Grip's buttons or
// does nothing; otherwise a line for each of its buttons that does something,
// or with oneLine a line that says only that.
void AddGroup(std::vector<Line>& lines, const BindValues& binds, const Group& group, const SettingValues* values,
              bool oneLine)
{
    bool none = true, keys = true, grip = true;
    u32 colors[4] = {};
    static const int place[4] = {1, 3, 0, 2}; // up, down, left, right in Line::Colors
    for (int i = 0; i < 4; i++)
    {
        const Use use = UseOf(binds, group.Buttons[i]);
        const bool one = use.Alone.size() == 1 && !use.Combined;
        none &= use.None();
        keys &= one && use.Alone[0] == group.Keys[i];
        grip &= one && IsGrip(use.Alone[0]);
        if (grip)
            colors[place[i]] = GripColor(use.Alone[0]);
    }
    if (none || keys || grip)
    {
        Line line = {group.Icon, group.All(), T(none ? "None" : grip ? "Guitar Grip" : group.Name)};
        line.Used = !none;
        line.Grip = grip;
        std::copy(colors, colors + 4, line.Colors);
        static const u32 arrows[4] = {UiIcons::ArrowLeft, UiIcons::ArrowUp, UiIcons::ArrowRight, UiIcons::ArrowDown};
        std::copy_n(arrows, 4, line.Shown);
        lines.push_back(line);
    }
    else if (oneLine)
        lines.push_back({group.Icon, group.All(), T("Several functions")});
    else
        for (int i : group.Order)
            if (!UseOf(binds, group.Buttons[i]).None())
                lines.push_back(LineOf(binds, group.Buttons[i], values));
}

// The lines of one Joy-Con from top to bottom; the D-pad's four buttons and
// A, B, X and Y have one each. small: without those, which show their DS key
// on the picture.
std::vector<Line> Lines(const BindValues& allBinds, Grip grip, bool left, const SettingValues* values, bool small)
{
    const BindValues binds = InGame(allBinds, grip);
    std::vector<Line> lines;
    auto add = [&](u64 button) { lines.push_back(LineOf(binds, button, values)); };
    add(left ? Button::ZL : Button::ZR);
    add(left ? Button::L : Button::R);
    add(left ? Button::Minus : Button::Plus);
    auto addEach = [&](const Group& group) {
        for (int i : group.Order)
            add(group.Buttons[i]);
    };
    if (!left && !small)
        addEach(kFaces);
    // The pointer takes the whole stick (WithPointer).
    if (!left && binds[(size_t)Bind::PointerTouch])
        lines.push_back({kStickR.Icon, kStickR.All(), T("Touch pointer")});
    else
        AddGroup(lines, binds, left ? kStickL : kStickR, values, small);
    add(left ? Button::StickL : Button::StickR);
    if (left && !small)
        addEach(kDirections);
    // As they are on the Joy-Cons' sides, from the top.
    add(left ? Button::LeftSL : Button::RightSR);
    add(left ? Button::LeftSR : Button::RightSL);
    // Only the grip's: nothing for most games, but "None" would deny it.
    if (grip == Grip::AllGames)
        for (Line& line : lines)
            if (!line.Used && GripOn(allBinds, line.Buttons))
                line.Text.clear();
    return lines;
}

// What is on a group's button of the picture: a letter, an arrow, or 0xFFFD
// for a dot; 0 for nothing. One that is the Guitar Grip's has its own, as on
// the Joy-Con, and the grip's color beside it (GripDisc).
constexpr u32 kDot = 0xFFFD;
u32 KeyLabel(const BindValues& binds, const Group& group, int index)
{
    const Use use = UseOf(binds, group.Buttons[index]);
    if (use.None())
        return 0;
    if (!use.Alone.empty() && IsGrip(use.Alone[0]))
    {
        static const u32 arrows[4] = {UiIcons::ArrowUp, UiIcons::ArrowDown, UiIcons::ArrowLeft, UiIcons::ArrowRight};
        static const u32 letters[4] = {'X', 'B', 'Y', 'A'};
        return (&group == &kFaces ? letters : arrows)[index];
    }
    if (!use.Alone.empty())
        switch (use.Alone[0])
        {
        case Bind::DSA: return 'A';
        case Bind::DSB: return 'B';
        case Bind::DSX: return 'X';
        case Bind::DSY: return 'Y';
        case Bind::DSL: return 'L';
        case Bind::DSR: return 'R';
        case Bind::DSUp: return UiIcons::ArrowUp;
        case Bind::DSDown: return UiIcons::ArrowDown;
        case Bind::DSLeft: return UiIcons::ArrowLeft;
        case Bind::DSRight: return UiIcons::ArrowRight;
        default: break;
        }
    return kDot;
}

void Disc(UiRender& ui, float x, float y, float radius, u32 color)
{
    ui.Rect(x - radius, y - radius, radius * 2, radius * 2, color, radius);
}

void Ring(UiRender& ui, float x, float y, float radius, float thickness, u32 color)
{
    ui.Outline(x - radius, y - radius, radius * 2, radius * 2, color, radius, thickness);
}

// The grip's color on one of its buttons: a small disc, set off from what
// is below it.
void GripDisc(UiRender& ui, float x, float y, float radius, u32 color, u32 ground)
{
    Disc(ui, x, y, radius * 1.3f, ground);
    Disc(ui, x, y, radius, color);
}

// The icon of a line; with grip, a button of the Guitar Grip has its color
// (a group's have theirs on the Joy-Con).
void DrawIcon(UiRender& ui, UiFont& font, const Line& line, const BindValues* grip, float x, float y, float size, u32 color)
{
    font.DrawCentered(ui, x, y, line.Icon, size, color);
    const bool one = !(line.Buttons & (line.Buttons - 1));
    if (const u32 own = grip && one ? GripOn(*grip, line.Buttons) : 0)
        GripDisc(ui, x + size * 0.37f, y - size * 0.3f, size * 0.12f, own, Theme::Colors().Ground);
}

// The Guitar Grip's colors with its name: the width, or drawn from x with
// its middle at y.
float GripLegend(UiRender& ui, UiFont& font, float size, bool draw, float x = 0, float y = 0, u32 color = 0)
{
    const float disc = size * 0.86f, pitch = size * 1.14f, textX = pitch * 3 + disc + size / 2;
    const char* name = T("Guitar Grip");
    if (draw)
    {
        for (int i = 0; i < 4; i++)
            Disc(ui, x + pitch * i + disc / 2, y, disc / 2, kGripColors[i]);
        font.Draw(ui, x + textX, y - font.LineHeight(size) / 2, name, size, color, FontWeight::Medium);
    }
    return textX + font.Measure(name, size, FontWeight::Medium);
}

// The width of a Joy-Con of height h, in whole surface pixels.
float WidthOf(const UiRender& ui, float h)
{
    return roundf(h * kWidth * ui.Scale()) / ui.Scale();
}

// A Joy-Con of height h with its body's top left at x, y (on whole surface
// pixels). The buttons of lit have the accent color; with grip, the Guitar
// Grip's buttons in it have their GripDisc.
void DrawJoyCon(UiRender& ui, UiFont& font, float x, float y, float h, bool left, const BindValues& binds, u64 lit,
                const BindValues* grip = nullptr)
{
    const Palette& c = Theme::Colors();
    const float k = h / kUnits, w = WidthOf(ui, h);
    const float scale = ui.Scale();
    auto snap = [&](float v) { return roundf(v * scale) / scale; };
    // From the outer side, and the inner side, next to the console.
    auto across = [&](float units) { return left ? x + units * k : x + w - units * k; };
    const float inner = left ? x + w : x;
    const u32 own = left ? Theme::kIconBlue : Theme::kIconRed;

    // ZL or ZR behind L or R, around the body's upper corner: the corner of
    // an outline, with round ends. The outline is cut level, above the slanted
    // end of the arc; discs close together are the rest of it.
    const float corner = w * 0.62f;
    const float middleX = across(corner / k), middleY = y + corner;
    auto shoulder = [&](float distance, float thickness, float endUnits, float endSine, u64 button) {
        const float radius = corner + distance * k, t = thickness * k, outer = radius + t / 2;
        const u32 color = lit & button ? c.Accent : kShoulder;
        const float endX = across(endUnits), lowY = snap(middleY - outer * endSine);
        const float farX = middleX + (left ? -1 : 1) * outer;
        const float x0 = snap(std::min(endX, farX) - 1), x1 = snap(std::max(endX, farX) + 1), y0 = snap(middleY - outer - 1);
        const float cutX0 = left ? x0 : snap(endX), cutX1 = left ? snap(endX) : x1;
        ui.PushClip(cutX0, y0, cutX1 - cutX0, lowY - y0);
        ui.Outline(left ? farX : farX - outer * 4, middleY - outer, outer * 4, outer * 4, color, outer, t);
        ui.PopClip();
        for (float angle = asinf(endSine);; angle += t / 12 / radius)
        {
            const float discY = middleY - radius * sinf(angle);
            Disc(ui, middleX + (left ? -1 : 1) * radius * cosf(angle), discY, t / 2, color);
            if (discY + t / 2 < lowY)
                break;
        }
        Disc(ui, endX, middleY - radius, t / 2, color);
    };
    shoulder(13, 9, 84, 0.5f, left ? Button::ZL : Button::ZR);
    shoulder(3.5f, 8, 98, 0.34f, left ? Button::L : Button::R);

    // The body: large round corners outside, small ones inside.
    const float split = snap(left ? x + w - 12 * k : x + 12 * k), right = snap(x + w), bottom = snap(y + h);
    ui.PushClip(left ? x : split, y, left ? split - x : right - split, bottom - y);
    ui.Rect(left ? x : x - w, y, w * 2, h, kBody, corner);
    ui.PopClip();
    ui.PushClip(left ? split : x, y, left ? right - split : split - x, bottom - y);
    ui.Rect(x, y, w, h, kBody, 6 * k);
    ui.PopClip();
    ui.Rect(left ? inner - 4 * k : inner, y + 10 * k, 4 * k, h - 20 * k, own, 2 * k);

    // SL and SR on the inner side.
    auto side = [&](float top, u64 button) {
        ui.Rect(left ? inner + 1.5f * k : inner - 8.5f * k, y + top * k, 7 * k, 46 * k, lit & button ? c.Accent : kSide,
                2.5f * k);
    };
    side(70, left ? Button::LeftSL : Button::RightSR);
    side(205, left ? Button::LeftSR : Button::RightSL);

    auto label = [&](float cx, float cy, u32 what, u32 color) {
        if (what == kDot)
            Disc(ui, cx, cy, 3 * k, color);
        else if (what)
            font.DrawCentered(ui, cx, cy, what, (UiIcons::Has(what) ? 16.5f : 14.5f) * k, color, FontWeight::Medium);
    };
    auto keys = [&](float cy, const Group& group) {
        const float cx = across(51), d = 29 * k, r = 15 * k;
        const float at[4][2] = {{0, -d}, {0, d}, {-d, 0}, {d, 0}};
        for (int i = 0; i < 4; i++)
        {
            const float bx = cx + at[i][0], by = cy + at[i][1];
            const bool on = lit & group.Buttons[i];
            Disc(ui, bx, by, r, on ? c.Accent : kKey);
            Ring(ui, bx, by, r, 1.2f * k, on ? c.Accent : kKeyEdge);
            label(bx, by, KeyLabel(binds, group, i), on ? c.AccentInk : kKeyInk);
            if (const u32 color = grip ? GripOn(*grip, group.Buttons[i]) : 0)
                GripDisc(ui, bx + 11.5f * k, by - 11.5f * k, 5 * k, color, kBody);
        }
    };
    // Pressed in, the stick's top is lit; pushed, an arrow on it is.
    auto stick = [&](float cy, const Group& group, u64 press) {
        const float cx = across(51);
        Ring(ui, cx, cy, 30.5f * k, 3 * k, own);
        Disc(ui, cx, cy, 25.5f * k, kKey);
        Ring(ui, cx, cy, 25.5f * k, 1.2f * k, kKeyEdge);
        if (lit & press)
            Disc(ui, cx, cy, 17.5f * k, c.Accent);
        else
            Ring(ui, cx, cy, 17.5f * k, 1.2f * k, kKeyEdge);
        static const u32 arrows[4] = {UiIcons::ArrowUp, UiIcons::ArrowDown, UiIcons::ArrowLeft, UiIcons::ArrowRight};
        const float d = 9.5f * k;
        const float at[4][2] = {{0, -d}, {0, d}, {-d, 0}, {d, 0}};
        for (int i = 0; i < 4; i++)
        {
            if (lit & group.Buttons[i])
                label(cx + at[i][0], cy + at[i][1], arrows[i], c.Accent);
            if (const u32 color = grip ? GripOn(*grip, group.Buttons[i]) : 0)
                GripDisc(ui, cx + at[i][0] * 2.4f, cy + at[i][1] * 2.4f, 5 * k, color, kKey);
        }
    };
    if (left)
    {
        stick(y + 92 * k, kStickL, Button::StickL);
        keys(y + 188 * k, kDirections);
    }
    else
    {
        keys(y + 92 * k, kFaces);
        stick(y + 188 * k, kStickR, Button::StickR);
    }

    const float markX = across(88), markY = y + 34 * k;
    const u32 mark = lit & (left ? Button::Minus : Button::Plus) ? c.Accent : kMark;
    ui.Rect(markX - 9 * k, markY - 2.5f * k, 18 * k, 5 * k, mark, 1.5f * k);
    if (!left)
        ui.Rect(markX - 2.5f * k, markY - 9 * k, 5 * k, 18 * k, mark, 1.5f * k);

    const float otherX = across(left ? 84 : 76);
    if (left)
        ui.Rect(otherX - 8 * k, y + 248 * k, 16 * k, 16 * k, kUnused, 3 * k);
    else
    {
        Disc(ui, otherX, y + 250 * k, 9 * k, kUnused);
        ui.Rect(otherX - 8 * k, y + 272 * k, 16 * k, 14 * k, kUnused, 3 * k);
    }
}

// Text beside an icon, its middle at y, on up to maxLines lines: in the
// largest of the sizes from size down to least at which no word is broken
// and no character (of Japanese or Chinese) is left alone on the last line.
// x: where it starts, or ends when it is left of the icon.
void DrawBeside(UiRender& ui, UiFont& font, float x, float y, float width, bool endsAtX, const std::string& text,
                float size, float least, size_t maxLines, u32 color, FontWeight weight)
{
    std::vector<std::string> lines;
    for (;; size--)
    {
        bool whole = true;
        lines = font.WrappedLines(width, text.c_str(), size, weight, &whole);
        size_t last = 0; // characters on the last line
        if (!lines.empty())
            for (const char ch : lines.back())
                last += (ch & 0xC0) != 0x80;
        if ((whole && lines.size() <= maxLines && (lines.size() < 2 || last > 1)) || size - 1 < least)
            break;
    }
    // What still does not fit goes on the last line, which is cut.
    while (lines.size() > maxLines)
    {
        const std::string last = lines.back();
        lines.pop_back();
        lines.back() += " " + last;
    }
    const float step = size * 1.22f;
    float top = y - step * (lines.size() - 1) / 2 - font.LineHeight(size) / 2;
    for (const std::string& line : lines)
    {
        const float lw = std::min(font.Measure(line.c_str(), size, weight), width);
        font.Draw(ui, endsAtX ? x - lw : x, top, line.c_str(), size, color, weight, width + 0.5f);
        top += step;
    }
}

// The sizes of the large picture's lines, by how far apart they are.
struct LineSizes
{
    float Icon, Text, Note;
    explicit LineSizes(float step)
    {
        const float k = std::max(0.7f, step / 54);
        Icon = 46 * k;
        Text = roundf(19 * k);
        Note = roundf(15.5f * k);
    }
    float Ink() const { return Icon * 0.4f; } // half the width of what an icon shows
};

// A line of the large picture: its icon with its middle at iconX, y, and
// beside it what it does, on its left with endsAtX, room wide.
void DrawLine(UiRender& ui, UiFont& font, const Line& line, const BindValues* grip, const LineSizes& sizes,
              float iconX, float y, bool endsAtX, float room, u64 lit)
{
    const Palette& c = Theme::Colors();
    const float size = sizes.Text, noteSize = sizes.Note, beside = sizes.Ink() + 8;
    const float textX = endsAtX ? iconX - beside : iconX + beside;
    const bool two = line.Grip || !line.Note.empty(), on = lit & line.Buttons;
    DrawIcon(ui, font, line, grip, iconX, y, sizes.Icon, on ? c.Accent : c.Ink);
    DrawBeside(ui, font, textX, two ? y - size * 0.56f : y, room, endsAtX, line.Text, size, size - 4, 1,
               on ? c.Accent : line.Used ? c.Ink : c.Dim, FontWeight::Regular);
    const float noteY = y + size * 0.7f;
    if (line.Grip)
    {
        // The four buttons in the grip's colors.
        const float pitch = noteSize * 1.3f, from = endsAtX ? textX - pitch * 4 : textX;
        // Arrows level with each other: the triangles' boxes, not their
        // middles.
        const float glyph = noteSize, off = UiIcons::Has(line.Shown[0]) ? glyph / 8 : 0;
        static const float move[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        for (int a = 0; a < 4; a++)
            font.DrawCentered(ui, from + pitch * (a + 0.5f) + move[a][0] * off, noteY + move[a][1] * off,
                              line.Shown[a], glyph, line.Colors[a], FontWeight::Medium);
    }
    else if (two)
        DrawBeside(ui, font, textX, noteY, room, endsAtX, line.Note, noteSize, noteSize - 3, 1, c.Dim,
                   FontWeight::Regular);
}

// The hotkeys of several buttons on a band, in rows and columns: the buttons
// and the name, the whole lit while all of its buttons are held.
void DrawCombos(UiRender& ui, UiFont& font, const BindValues& binds, const std::vector<Bind>& combos, u64 lit, float x,
                float y, float w, float h, int rows, int columns)
{
    if (combos.empty())
        return;
    const Palette& c = Theme::Colors();
    const bool large = h / rows > 50;
    const float pad = large ? 24 : 8;
    ui.Rect(x, y, w, h, c.Panel, 14);
    const float columnW = (w - 2 * pad) / columns, rowH = (h - 8) / rows;
    const float keyIcon = large ? 44 : 32, keySize = large ? 20 : 16, plus = large ? 26 : 18;
    for (int i = 0; i < (int)combos.size(); i++)
    {
        const float rowY = y + 4 + rowH * (i / columns + 0.5f);
        const u64 mask = binds[(size_t)combos[i]];
        // The icons first, to place the whole in the middle of its column.
        // SL and SR are on both Joy-Cons: those are named.
        struct Part
        {
            u32 Icon;
            std::string Text;
            float W;
            bool On;
        };
        std::vector<Part> parts;
        float width = 0;
        for (const ButtonIcon& b : kIcons)
            if (mask & b.Button)
            {
                Part p = {b.Icon, "", keyIcon * 0.8f, (lit & b.Button) != 0};
                if (b.Button & kSideButtons)
                {
                    p.Text = ButtonsLabel(b.Button, true);
                    p.W = font.Measure(p.Text.c_str(), keySize);
                }
                width += p.W + (parts.empty() ? 0 : plus);
                parts.push_back(p);
            }
        const float columnX = x + pad + columnW * (i % columns);
        if ((lit & mask) == mask)
            ui.Rect(columnX + 4, rowY - rowH / 2 + 2, columnW - 8, rowH - 4, c.Selection, 10);
        const char* name = T(Binding(combos[i]).Name);
        const float room = columnW - 16 - width - 12;
        const float nameW = std::min(std::max(room, 0.f), font.Measure(name, keySize, FontWeight::Medium));
        float partX = columnX + (columnW - (width + 12 + nameW)) / 2;
        for (size_t p = 0; p < parts.size(); p++)
        {
            if (p)
            {
                const float plusW = font.Measure("+", keySize);
                font.Draw(ui, partX + (plus - plusW) / 2, rowY - font.LineHeight(keySize) / 2, "+", keySize, c.Dim);
                partX += plus;
            }
            const u32 partInk = parts[p].On ? c.Accent : c.Ink;
            if (parts[p].Text.empty())
                font.DrawCentered(ui, partX + parts[p].W / 2, rowY, parts[p].Icon, keyIcon, partInk);
            else
                font.Draw(ui, partX, rowY - font.LineHeight(keySize) / 2, parts[p].Text.c_str(), keySize, partInk);
            partX += parts[p].W;
        }
        if (room > 0)
            DrawBeside(ui, font, partX + 12, rowY, room, false, name, keySize, keySize - 4, 1, c.Accent, FontWeight::Medium);
    }
}

// DrawLarge with the Switch held in portrait: the Joy-Cons above, and each
// one's lines in a column below it.
void DrawTall(UiRender& ui, UiFont& font, const BindValues& allBinds, Grip grip, const SettingValues& values, u64 lit,
              float y, float bottom)
{
    const BindValues binds = InGame(allBinds, grip);
    const BindValues* discs = grip == Grip::In ? &allBinds : nullptr;
    const float scale = ui.Scale();
    auto snap = [&](float v) { return roundf(v * scale) / scale; };

    // The hotkeys of several buttons at the bottom, two beside each other.
    constexpr float kSide = 16, kComboH = 38;
    const std::vector<Bind> combos = Combos(binds);
    const int comboRows = ((int)combos.size() + 1) / 2;
    const float bandH = combos.empty() ? 0 : comboRows * kComboH + 8, bandY = bottom - bandH;

    // The Joy-Cons as large as the lines leave room for.
    const std::vector<Line> both[2] = {Lines(allBinds, grip, true, &values, false),
                                       Lines(allBinds, grip, false, &values, false)};
    const size_t count = std::max(both[0].size(), both[1].size());
    constexpr float kAbove = 26, kBelow = 20, kStep = 44, kGap = 96;
    const float room = bandY - y - kAbove - 2 * kBelow;
    const float height = std::clamp(room - count * kStep, 320.f, 430.f);
    const float jw = WidthOf(ui, height), middle = ui.Width() / 2, top = snap(y + kAbove);
    DrawJoyCon(ui, font, snap(middle - kGap / 2 - jw), top, height, true, binds, lit, discs);
    DrawJoyCon(ui, font, snap(middle + kGap / 2), top, height, false, binds, lit, discs);

    const float step = std::min((room - height) / count, 50.f), firstY = top + height + kBelow + step / 2;
    const LineSizes sizes(step);
    const float columnW = (ui.Width() - 2 * kSide) / 2, iconAt = 8 + sizes.Ink();
    for (int side = 0; side < 2; side++)
    {
        const float x = kSide + columnW * side;
        for (size_t i = 0; i < both[side].size(); i++)
            DrawLine(ui, font, both[side][i], discs, sizes, x + iconAt, firstY + i * step, false,
                     columnW - iconAt - sizes.Ink() - 8 - 12, lit);
    }
    DrawCombos(ui, font, binds, combos, lit, kSide, bandY, ui.Width() - 2 * kSide, bandH, comboRows,
               std::min((int)combos.size(), 2));
}

}

void DrawSmall(UiRender& ui, UiFont& font, const BindValues& allBinds, Grip grip, Bind selected, float x, float y,
               float w, float h)
{
    const Palette& c = Theme::Colors();
    const float scale = ui.Scale();
    auto snap = [&](float v) { return roundf(v * scale) / scale; };
    const BindValues binds = InGame(allBinds, grip);
    // For all games the grip's colors are there while one of its rows is
    // selected.
    const BindValues* discs = grip == Grip::In || (grip == Grip::AllGames && IsGrip(selected)) ? &allBinds : nullptr;
    // The grip's rows light their buttons without it too.
    const u64 lit = selected == Bind::Count ? 0 : (IsGrip(selected) ? allBinds : binds)[(size_t)selected];

    ui.Rect(x, y, w, h, c.Ground, 14);

    constexpr float kHeight = 226, kGap = 22;
    constexpr float kIcon = 30, kInk = 12;  // an icon, and half the width of what it shows
    constexpr float kClear = 12, kMargin = 8; // for the shoulder buttons; at the panel's sides
    const float jw = WidthOf(ui, kHeight), middle = x + w / 2;
    const float top = snap(y + 26), leftX = snap(middle - kGap / 2 - jw), rightX = snap(middle + kGap / 2);
    DrawJoyCon(ui, font, leftX, top, kHeight, true, binds, lit, discs);
    DrawJoyCon(ui, font, rightX, top, kHeight, false, binds, lit, discs);

    for (int side = 0; side < 2; side++)
    {
        const bool left = side == 0;
        const std::vector<Line> lines = Lines(allBinds, grip, left, nullptr, true);
        const float iconX = left ? leftX - kClear - kInk - 2 : rightX + jw + kClear + kInk + 2;
        const float textX = left ? iconX - kInk - 5 : iconX + kInk + 5;
        const float room = left ? textX - x - kMargin : x + w - kMargin - textX;
        for (size_t i = 0; i < lines.size(); i++)
        {
            const Line& line = lines[i];
            const float lineY = top + i * 33.f;
            const bool on = lit & line.Buttons;
            DrawIcon(ui, font, line, discs, iconX, lineY, kIcon, on ? c.Accent : c.Ink);
            DrawBeside(ui, font, textX, lineY, room, left, line.Text, 14, 11, 2,
                       on ? c.Accent : line.Used ? c.Ink : c.Dim, FontWeight::Regular);
        }
    }

    // The hotkeys of several buttons, and below them what the grip's colors
    // are: as many as fit on three lines. The selected one is always there.
    constexpr float kSize = 14, kStep = 21, kBetween = 22, kAfter = 7;
    struct Entry
    {
        Bind Id;
        std::string Keys, Name;
        float KeysW, W;
    };
    std::vector<Entry> entries;
    for (Bind b : Combos(binds))
    {
        Entry e = {b, ButtonsLabel(binds[(size_t)b], true), T(Binding(b).Name), 0, 0};
        e.KeysW = font.Measure(e.Keys.c_str(), kSize);
        e.W = e.KeysW + kAfter + font.Measure(e.Name.c_str(), kSize, FontWeight::Medium);
        entries.push_back(e);
    }
    const bool legend = discs && GripOn(allBinds, Button::All);
    if (legend)
        entries.push_back({Bind::GuitarGreen, "", "", 0, GripLegend(ui, font, kSize, false)});
    const float room = w - 2 * kMargin;
    bool apart = legend; // the grip on a line of its own, when there is one left
    auto flow = [&]() {
        std::vector<std::vector<const Entry*>> rows;
        float used = 0;
        for (const Entry& e : entries)
        {
            if (rows.empty() || used + kBetween + e.W > room || (apart && IsGrip(e.Id)))
            {
                rows.emplace_back();
                used = -kBetween;
            }
            rows.back().push_back(&e);
            used += kBetween + e.W;
        }
        return rows;
    };
    std::vector<std::vector<const Entry*>> rows = flow();
    if (rows.size() > 3)
    {
        apart = false;
        rows = flow();
    }
    if (rows.size() > 3)
    {
        std::stable_partition(entries.begin(), entries.end(), [&](const Entry& e) { return IsGrip(e.Id); });
        std::stable_partition(entries.begin(), entries.end(), [&](const Entry& e) { return e.Id == selected; });
        rows = flow();
        rows.resize(3);
    }
    const float from = top + kHeight, until = y + h;
    float rowY = from + (until - from - kStep * rows.size()) / 2;
    for (const auto& row : rows)
    {
        float width = kBetween * (row.size() - 1);
        for (const Entry* e : row)
            width += e->W;
        float entryX = middle - std::min(width, room) / 2;
        for (const Entry* e : row)
        {
            const bool on = e->Id == selected || (IsGrip(e->Id) && IsGrip(selected));
            if (IsGrip(e->Id))
                GripLegend(ui, font, kSize, true, entryX, rowY + font.LineHeight(kSize) / 2, on ? c.Accent : c.Ink);
            else
            {
                font.Draw(ui, entryX, rowY, e->Keys.c_str(), kSize, on ? c.Accent : c.Dim);
                font.Draw(ui, entryX + e->KeysW + kAfter, rowY, e->Name.c_str(), kSize, on ? c.Accent : c.Ink,
                          FontWeight::Medium, room - e->KeysW - kAfter);
            }
            entryX += e->W + kBetween;
        }
        rowY += kStep;
    }
}

void DrawLarge(UiRender& ui, UiFont& font, const BindValues& allBinds, Grip grip, const SettingValues& values, u64 lit,
               float y, float bottom)
{
    if (ui.Width() < ui.Height())
    {
        DrawTall(ui, font, allBinds, grip, values, lit, y, bottom);
        return;
    }
    const Palette& c = Theme::Colors();
    const BindValues binds = InGame(allBinds, grip);
    const float scale = ui.Scale();
    auto snap = [&](float v) { return roundf(v * scale) / scale; };

    // The hotkeys of several buttons are in a band at the bottom.
    constexpr float kBandH = 78;
    const float bandY = bottom - kBandH;

    constexpr float kHeight = 440, kGap = 42;
    const float jw = WidthOf(ui, kHeight), middle = UiRender::kWidth / 2;
    const float top = snap(y + 12), leftX = snap(middle - kGap / 2 - jw), rightX = snap(middle + kGap / 2);
    const BindValues* discs = grip == Grip::In ? &allBinds : nullptr;
    DrawJoyCon(ui, font, leftX, top, kHeight, true, binds, lit, discs);
    DrawJoyCon(ui, font, rightX, top, kHeight, false, binds, lit, discs);

    // The lines of both sides level with each other; closer together when
    // buttons of a group have one each. The second, L's or R's, is far enough
    // down for its line to the Joy-Con to clear ZL or ZR.
    constexpr float kSecond = 51;
    const float firstY = top - 6;
    const std::vector<Line> both[2] = {Lines(allBinds, grip, true, &values, false),
                                       Lines(allBinds, grip, false, &values, false)};
    const float step = (bandY - 24 - firstY - kSecond) / (std::max(both[0].size(), both[1].size()) - 2);
    auto lineAt = [&](size_t i) { return firstY + (i ? kSecond + (i - 1) * step : 0); };
    const LineSizes sizes(step);
    const float ink = sizes.Ink();
    for (int side = 0; side < 2; side++)
    {
        const bool left = side == 0;
        const std::vector<Line>& lines = both[side];
        const float iconX = left ? leftX - 94 : rightX + jw + 94;
        const float textX = left ? iconX - ink - 8 : iconX + ink + 8;
        const float room = left ? textX - 28 : UiRender::kWidth - 28 - textX;
        for (size_t i = 0; i < lines.size(); i++)
            DrawLine(ui, font, lines[i], discs, sizes, iconX, lineAt(i), left, room, lit);

        // Where the shoulder buttons are, the first two lines.
        const float unit = kHeight / kUnits, corner = jw * 0.62f;
        const float arcX = left ? leftX + corner : rightX + jw - corner, arcY = top + corner;
        for (int i = 0; i < 2; i++)
        {
            const float radius = corner + (i ? 3.5f : 13) * unit, lineY = lineAt(i), up = arcY - lineY;
            const float endX = arcX + (left ? -1 : 1) * sqrtf(std::max(0.f, radius * radius - up * up));
            const float startX = left ? iconX + ink + 8 : iconX - ink - 8;
            ui.Rect(std::min(startX, endX), snap(lineY) - 0.5f, fabsf(endX - startX), 1.2f, c.Faint);
            Disc(ui, endX, snap(lineY) + 0.1f, 2.4f, c.Faint);
        }
    }

    const std::vector<Bind> combos = Combos(binds);
    const int count = (int)combos.size(), rows = count <= 3 ? 1 : 2;
    constexpr float kBandX = 150;
    DrawCombos(ui, font, binds, combos, lit, kBandX, bandY, UiRender::kWidth - 2 * kBandX, kBandH, rows,
               rows == 1 ? count : (count + 1) / 2);
}

void DrawGrip(UiRender& ui, UiFont& font, const BindValues& binds, float x, float y, float w)
{
    const Palette& c = Theme::Colors();
    constexpr float kColor = 14, kAfter = 8, kIcon = 28, kPitch = 25;
    const float column = w / 4;
    for (int i = 0; i < 4; i++)
    {
        const u64 mask = binds[(size_t)Bind::GuitarGreen + i];
        std::vector<u32> icons;
        for (const ButtonIcon& b : kIcons)
            if ((mask & b.Button) && kColor + kAfter + kPitch * (icons.size() + 1) <= column)
                icons.push_back(b.Icon);
        const float width = kColor + kAfter + kPitch * std::max<size_t>(icons.size(), 1);
        float at = x + column * i + (column - width) / 2;
        Disc(ui, at + kColor / 2, y, kColor / 2, kGripColors[i]);
        at += kColor + kAfter + kPitch / 2;
        for (u32 icon : icons)
        {
            font.DrawCentered(ui, at, y, icon, kIcon, c.Ink);
            at += kPitch;
        }
        if (icons.empty())
            ui.Rect(at - 5, y - 1, 10, 2, c.Faint);
    }
}

}
}

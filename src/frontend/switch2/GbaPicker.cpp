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

#include "GbaPicker.h"

#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <switch.h>

#include "Archive.h"
#include "Lang.h"
#include "Log.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiSound.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// Layout, in logical pixels of the 1280x720 screen: a card over the game.
constexpr float kCardX = 140, kCardY = 24, kCardW = 1000, kCardH = 616;
constexpr float kRowsTop = kCardY + 96;
constexpr float kRowsBottom = kCardY + kCardH - 16;
constexpr float kRowH = 60, kRowStep = 66;
constexpr float kFooterY = 664, kFooterH = 56;

constexpr int kRepeatDelay = 15;
constexpr int kRepeatRate = 5;
constexpr float kDragThreshold = 12;

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kPageUp = HidNpadButton_L;
constexpr u64 kPageDown = HidNpadButton_R;

std::string JoinPath(const std::string& dir, const std::string& name)
{
    if (!dir.empty() && dir.back() == '/')
        return dir + name;
    return dir + "/" + name;
}

// The folder above (for a zip, the zip's folder); the root stays the root.
std::string ParentOf(const std::string& dir)
{
    const size_t root = dir.find(":/");
    const size_t rootEnd = (root == std::string::npos) ? 1 : root + 2;
    std::string d = dir;
    while (d.size() > rootEnd && d.back() == '/')
        d.pop_back();
    const size_t slash = d.find_last_of('/');
    if (slash == std::string::npos || slash + 1 <= rootEnd)
        return d.substr(0, rootEnd);
    return d.substr(0, slash);
}

std::string SizeText(u64 bytes)
{
    char out[32];
    if (bytes >= 1024 * 1024)
        snprintf(out, sizeof(out), "%llu MB", (unsigned long long)((bytes + 512 * 1024) / (1024 * 1024)));
    else
        snprintf(out, sizeof(out), "%llu KB", (unsigned long long)((bytes + 512) / 1024));
    return out;
}

u32 WithAlpha(u32 color, u32 alpha)
{
    return (alpha << 24) | (color & 0xFFFFFF);
}

}

void GbaPicker::Open(const std::string& dir, const std::string& current)
{
    Current = current;
    Chosen.clear();
    Message.clear();
    RepeatFrames = 0;
    PendingDown = 0;
    TouchWasDown = Dragging = false;
    Dir.clear();
    if (!OpenDir(dir) && !OpenDir(ParentOf(dir)) && dir != "sdmc:/")
        OpenDir("sdmc:/");
}

bool GbaPicker::OpenDir(const std::string& dir)
{
    if (dir.empty())
        return false;
    if (Archive::IsZipName(dir) && FileExists(dir))
        return OpenZip(dir);
    DIR* d = opendir(dir.c_str());
    if (!d)
    {
        LogPrint("gba picker: cannot open \"%s\" (errno %d)\n", dir.c_str(), errno);
        Message = TF("Cannot open %s", dir.c_str());
        return false;
    }
    std::vector<Item> items;
    while (struct dirent* e = readdir(d))
    {
        if (e->d_name[0] == '.')
            continue;
        const bool isDir = e->d_type == DT_DIR;
        const bool isZip = !isDir && Archive::IsZipName(e->d_name);
        if (!isDir && !isZip && !Archive::IsGbaName(e->d_name))
            continue;
        Item item;
        item.Name = e->d_name;
        item.Path = JoinPath(dir, item.Name);
        item.IsDir = isDir;
        item.IsZip = isZip;
        items.push_back(std::move(item));
    }
    closedir(d);
    SetItems(std::move(items), dir);
    return true;
}

bool GbaPicker::OpenZip(const std::string& zip)
{
    Archive::Zip z;
    if (!z.Open(zip))
    {
        LogPrint("gba picker: cannot open \"%s\" as a zip (%s)\n", zip.c_str(), Archive::ErrorName(z.LastError()));
        Message = TF("%s cannot be read as a zip", FileNameOf(zip).c_str());
        return false;
    }
    std::vector<Item> items;
    for (const Archive::Member& m : z.Members(Archive::IsGbaName))
    {
        Item item;
        item.Name = m.Name;
        item.Path = Archive::Join(zip, m.Name);
        item.Size = m.Size;
        items.push_back(std::move(item));
    }
    if (items.empty())
    {
        Message = TF("No GBA ROMs in %s", FileNameOf(zip).c_str());
        return false;
    }
    SetItems(std::move(items), zip);
    return true;
}

void GbaPicker::SetItems(std::vector<Item> items, const std::string& dir)
{
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b)
    {
        if (a.IsDir != b.IsDir)
            return a.IsDir;
        return strcasecmp(a.Name.c_str(), b.Name.c_str()) < 0;
    });
    // Going up selects the folder we came from; opening one, the chosen ROM.
    const std::string previous = Dir;
    Items = std::move(items);
    Dir = dir;
    auto find = [&](auto match) {
        for (size_t i = 0; i < Items.size(); i++)
            if (match(Items[i]))
                return (int)i;
        return -1;
    };
    auto inside = [&](const Item& item) {
        if (Current.empty() || !(item.IsDir || item.IsZip))
            return false;
        const char next = item.IsZip ? Archive::kSeparator : '/';
        return Current.size() > item.Path.size() && Current.compare(0, item.Path.size(), item.Path) == 0 &&
               Current[item.Path.size()] == next;
    };
    int select = find([&](const Item& item) { return item.Path == previous; });
    if (select < 0)
        select = find([&](const Item& item) { return !Current.empty() && item.Path == Current; });
    if (select < 0)
        select = find(inside);
    Scroll = ScrollTarget = 0;
    Select(std::max(select, 0));
    Scroll = ScrollTarget;
    LogPrint("gba picker: \"%s\": %zu entries\n", dir.c_str(), Items.size());
}

void GbaPicker::ReadInfo(Item& item)
{
    if (item.HaveInfo || item.IsDir || item.IsZip)
        return;
    item.HaveInfo = true;
    u8 header[0xC0] = {};
    size_t got = 0;
    std::string zip, inner;
    if (Archive::Split(item.Path, zip, inner))
    {
        Archive::Zip z;
        if (z.Open(zip))
            got = z.ReadAt(inner, 0, header, sizeof(header));
    }
    else if (FILE* f = fopen(item.Path.c_str(), "rb"))
    {
        got = fread(header, 1, sizeof(header), f);
        struct stat st;
        if (fstat(fileno(f), &st) == 0)
            item.Size = (u64)st.st_size;
        fclose(f);
    }
    item.IsGba = got == sizeof(header) && header[0xB2] == 0x96;
    if (item.IsGba)
    {
        char title[13] = {}, code[5] = {};
        memcpy(title, &header[0xA0], 12);
        memcpy(code, &header[0xAC], 4);
        for (char* c = title; *c; c++)
            if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7F)
                *c = ' ';
        item.Title = title;
        while (!item.Title.empty() && item.Title.back() == ' ')
            item.Title.pop_back();
        for (char* c = code; *c; c++)
            if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7F)
                *c = '?';
        item.Code = code;
    }
    struct stat st;
    if (stat(SavePathForROM(item.Path).c_str(), &st) == 0)
        item.SaveSize = (long)st.st_size;
}

float GbaPicker::ViewHeight() const
{
    return kRowsBottom - kRowsTop;
}

void GbaPicker::Select(int index)
{
    if (Items.empty())
    {
        Selected = 0;
        return;
    }
    Selected = std::clamp(index, 0, (int)Items.size() - 1);
    const float top = Selected * kRowStep, bottom = top + kRowH;
    if (top < ScrollTarget)
        ScrollTarget = top;
    if (bottom > ScrollTarget + ViewHeight())
        ScrollTarget = bottom - ViewHeight();
    const float maxScroll = std::max(0.f, Items.size() * kRowStep - (kRowStep - kRowH) - ViewHeight());
    ScrollTarget = std::clamp(ScrollTarget, 0.f, maxScroll);
}

GbaPicker::Result GbaPicker::Activate()
{
    if (Items.empty())
        return Result::None;
    Item& item = Items[Selected];
    if (item.IsDir || item.IsZip)
    {
        const std::string path = item.Path;
        if (OpenDir(path))
            Message.clear();
        return Result::None;
    }
    ReadInfo(item);
    if (!item.IsGba)
    {
        Message = TF("%s is not a GBA ROM", item.Name.c_str());
        return Result::None;
    }
    Chosen = item.Path;
    LogPrint("gba picker: chose %s\n", Chosen.c_str());
    return Result::Chosen;
}

GbaPicker::Result GbaPicker::Back()
{
    // Up one folder, past those that cannot be opened; at the root, close.
    std::string from = Dir;
    for (std::string parent = ParentOf(from); parent != from && !parent.empty(); parent = ParentOf(from))
    {
        if (OpenDir(parent))
        {
            Message.clear();
            return Result::None;
        }
        from = parent;
    }
    return Result::Cancelled;
}

GbaPicker::Result GbaPicker::Update(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    const int before = Selected;
    const std::string dirBefore = Dir;
    Result result = Result::None;
    down |= PendingDown;
    PendingDown = 0;

    HandleTouch(touching, touchX, touchY, result);
    if (result == Result::None)
    {
        const u64 dirMask = kUp | kDown | kPageUp | kPageDown;
        u64 nav = 0;
        if (down & dirMask)
        {
            RepeatFrames = 0;
            nav = down & dirMask;
        }
        else if (held & dirMask)
        {
            RepeatFrames++;
            if (RepeatFrames >= kRepeatDelay && (RepeatFrames - kRepeatDelay) % kRepeatRate == 0)
                nav = held & dirMask;
        }
        else
            RepeatFrames = 0;

        const int page = std::max(1, (int)(ViewHeight() / kRowStep) - 1);
        if (nav & kUp)
            Select(Selected - 1);
        else if (nav & kDown)
            Select(Selected + 1);
        else if (nav & kPageUp)
            Select(Selected - page);
        else if (nav & kPageDown)
            Select(Selected + page);

        if (down & HidNpadButton_A)
            result = Activate();
        else if (down & HidNpadButton_B)
            result = Back();
        else if (down & HidNpadButton_X)
            result = Result::Cancelled;
    }

    if (Selected != before || Dir != dirBefore || result != Result::None)
        UiSound::Click();
    return result;
}

void GbaPicker::HandleTouch(bool touching, float x, float y, Result& result)
{
    if (touching && !TouchWasDown)
    {
        TouchStartX = x;
        TouchStartY = y;
        TouchLastY = y;
        Dragging = false;
    }
    else if (touching && TouchWasDown)
    {
        const bool inList = TouchStartX >= kCardX && TouchStartX < kCardX + kCardW && TouchStartY >= kRowsTop &&
                            TouchStartY < kRowsBottom;
        if (inList)
        {
            if (!Dragging && fabsf(y - TouchStartY) > kDragThreshold)
                Dragging = true;
            if (Dragging)
            {
                const float maxScroll =
                    std::max(0.f, Items.size() * kRowStep - (kRowStep - kRowH) - ViewHeight());
                Scroll = std::clamp(Scroll - (y - TouchLastY), 0.f, maxScroll);
                ScrollTarget = Scroll;
            }
        }
        TouchLastY = y;
    }
    else if (!touching && TouchWasDown)
    {
        if (!Dragging)
            Tap(TouchStartX, TouchStartY, result);
        Dragging = false;
    }
    TouchWasDown = touching;
}

void GbaPicker::Tap(float x, float y, Result& result)
{
    for (const Hint& h : Hints)
    {
        if (x >= h.X && x < h.X + h.W && y >= h.Y && y < h.Y + h.H)
        {
            PendingDown |= h.Button;
            return;
        }
    }
    if (x < kCardX || x >= kCardX + kCardW || y < kRowsTop || y >= kRowsBottom)
        return;
    const float offset = y - kRowsTop + Scroll;
    const int index = (int)floorf(offset / kRowStep);
    if (index < 0 || index >= (int)Items.size() || offset - index * kRowStep >= kRowH)
        return;
    // A tap on the selected row opens or chooses it; elsewhere it selects.
    if (index == Selected)
        result = Activate();
    else
        Select(index);
}

void GbaPicker::Render(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    Font.SetScale(ui.Scale());
    const float d = ScrollTarget - Scroll;
    Scroll = fabsf(d) < 0.5f ? ScrollTarget : Scroll + d * 0.35f;

    ui.Rect(0, 0, UiRender::kWidth, UiRender::kHeight, 0xA8000000);
    ui.Rect(kCardX, kCardY, kCardW, kCardH, WithAlpha(c.Panel, 0xF8), 18);
    Font.Draw(ui, kCardX + 28, kCardY + 22, T("Choose the GBA game"), 22, c.Ink, FontWeight::Medium, kCardW - 56);
    Font.Draw(ui, kCardX + 28, kCardY + 56, Dir.c_str(), 15, c.Dim, FontWeight::Regular, kCardW - 56);

    if (Items.empty())
    {
        Font.DrawWrapped(ui, kCardX + 28, kRowsTop + 12, kCardW - 56,
                         T("No folders or GBA ROMs (.gba) here. B goes up a folder."), 17, c.Dim);
    }

    const float rowX = kCardX + 16, rowW = kCardW - 32;
    ui.PushClip(kCardX, kRowsTop - 6, kCardW, ViewHeight() + 12);
    const int first = std::max(0, (int)(Scroll / kRowStep) - 1);
    for (int i = first; i < (int)Items.size(); i++)
    {
        const float y = kRowsTop + i * kRowStep - Scroll;
        if (y > kRowsBottom)
            break;
        Item& item = Items[i];
        ReadInfo(item);
        if (i == Selected)
        {
            ui.Rect(rowX, y, rowW, kRowH, c.Selection, 12);
            ui.Outline(rowX - 3, y - 3, rowW + 6, kRowH + 6, c.Accent, 15, 3);
        }
        const bool current = !Current.empty() && item.Path == Current;
        if (current)
            ui.Rect(rowX + 8, y + kRowH / 2 - 3, 6, 6, c.Accent, 3);

        std::string sub;
        if (item.IsDir)
            sub = T("Folder");
        else if (item.IsZip)
            sub = T("Zip");
        else if (!item.IsGba)
            sub = T("Not a GBA ROM");
        else
        {
            sub = (item.Title.empty() ? std::string() : item.Title + " \xC2\xB7 ") + item.Code + " \xC2\xB7 " +
                  SizeText(item.Size) + " \xC2\xB7 ";
            sub += item.SaveSize < 0 ? std::string(T("No save")) : TF("Save %s", SizeText((u64)item.SaveSize).c_str());
        }
        Font.Draw(ui, rowX + 24, y + 8, item.Name.c_str(), 18, current ? c.Accent : c.Ink, FontWeight::Medium,
                  rowW - 48);
        Font.Draw(ui, rowX + 24, y + 34, sub.c_str(), 14, c.Dim, FontWeight::Regular, rowW - 48);
    }
    ui.PopClip();

    const float view = ViewHeight(), content = Items.size() * kRowStep;
    if (content > view)
    {
        const float barH = std::max(40.f, view * view / content);
        const float maxScroll = std::max(1.f, content - (kRowStep - kRowH) - view);
        const float barY = kRowsTop + (view - barH) * std::clamp(Scroll / maxScroll, 0.f, 1.f);
        ui.Rect(kCardX + kCardW - 10, kRowsTop, 4, view, c.Line, 2);
        ui.Rect(kCardX + kCardW - 10, barY, 4, barH, c.Faint, 2);
    }

    DrawFooter(ui);
}

void GbaPicker::DrawFooter(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, kFooterY, UiRender::kWidth, kFooterH, WithAlpha(c.Sidebar, 0xF4));
    ui.Rect(0, kFooterY, UiRender::kWidth, 1, c.Line);

    Hints.clear();
    auto add = [&](const char* key, const char* label, u64 button) { Hints.push_back({key, T(label), button, 0, 0, 0, 0}); };
    if (!Items.empty())
    {
        const Item& item = Items[Selected];
        add("A", item.IsDir || item.IsZip ? "Open" : "Choose", HidNpadButton_A);
    }
    add("B", "Back", HidNpadButton_B);
    add("X", "Cancel", HidNpadButton_X);

    float right = UiRender::kWidth - 28;
    for (auto it = Hints.rbegin(); it != Hints.rend(); ++it)
    {
        const float labelW = Font.Measure(it->Label, 16);
        const float w = 26 + 8 + labelW;
        const float x = right - w;
        const float y = kFooterY + 15;
        ui.Rect(x, y, 26, 26, c.Chip, 13);
        const float kw = Font.Measure(it->Key, 14, FontWeight::Medium);
        Font.Draw(ui, x + (26 - kw) / 2, y + 3, it->Key, 14, c.ChipInk, FontWeight::Medium);
        Font.Draw(ui, x + 34, y + 2, it->Label, 16, c.Ink);
        it->X = x - 8;
        it->Y = kFooterY;
        it->W = w + 16;
        it->H = kFooterH;
        right = x - 24;
    }

    const bool message = !Message.empty();
    Font.Draw(ui, 28, kFooterY + 17, message ? Message.c_str() : T("The save is the .sav next to the ROM"), 16,
              message ? c.Warn : c.Dim, FontWeight::Regular, std::max(0.f, right - 28 - 16));
}

}

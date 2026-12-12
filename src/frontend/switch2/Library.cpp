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

#include "Library.h"

#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <functional>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <switch.h>

#include "version.h"

#include "Archive.h"
#include "Config.h"
#include "GbaAuto.h"
#include "Log.h"
#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiSound.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// Layout, in logical pixels of the 1280x720 screen.
constexpr float kSidebarW = 252;
constexpr float kFooterY = 664;
constexpr float kFooterH = 56;
constexpr float kListX = kSidebarW;
constexpr float kListW = 568;
constexpr float kDetailX = kListX + kListW;
constexpr float kDetailW = UiRender::kWidth - kDetailX;
constexpr float kDetailButtonsY = 580;
constexpr float kRowsTop = 80;
constexpr float kRowsBottom = kFooterY - 8;
constexpr float kRowH = 76;
constexpr float kRowStep = 80;
constexpr float kNavTop = 96;
constexpr float kNavStep = 56;
constexpr float kNavH = 48;

// Held directions repeat after kRepeatDelay frames, then every kRepeatRate.
constexpr int kRepeatDelay = 15;
constexpr int kRepeatRate = 5;
constexpr float kDragThreshold = 12;

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight;
constexpr u64 kPageUp = HidNpadButton_L;
constexpr u64 kPageDown = HidNpadButton_R;

constexpr size_t kMaxRecent = 30;

const char* kPageNames[] = {"Recent", "Games", "Boot firmware", "Settings", "About", "Exit"};

// A ROM's file still there (for a ROM in a zip, the zip).
bool RomExists(const std::string& path)
{
    std::string zip, inner;
    return FileExists(Archive::Split(path, zip, inner) ? zip : path);
}

std::string ParentOf(const std::string& dir)
{
    size_t root = dir.find(":/");
    size_t rootEnd = (root == std::string::npos) ? 1 : root + 2;

    std::string d = dir;
    while (d.size() > rootEnd && d.back() == '/')
        d.pop_back();

    size_t slash = d.find_last_of('/');
    if (slash == std::string::npos || slash + 1 <= rootEnd)
        return d.substr(0, rootEnd);
    return d.substr(0, slash);
}

std::string JoinPath(const std::string& dir, const std::string& name)
{
    if (!dir.empty() && dir.back() == '/')
        return dir + name;
    return dir + "/" + name;
}

std::string StripExtension(const std::string& name)
{
    size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

std::string FormatSize(u64 bytes)
{
    char out[32];
    if (bytes >= 1024 * 1024)
        snprintf(out, sizeof(out), "%llu MB", (unsigned long long)((bytes + 512 * 1024) / (1024 * 1024)));
    else
        snprintf(out, sizeof(out), "%llu KB", (unsigned long long)((bytes + 512) / 1024));
    return out;
}

// The fourth letter of a game code names the region.
const char* RegionOf(char c)
{
    switch (c)
    {
    case 'J': return T("Japan");
    case 'E': return T("USA");
    case 'P': return T("Europe");
    case 'K': return T("Korea");
    case 'C': return T("China");
    case 'D': return T("Germany");
    case 'F': return T("France");
    case 'I': return T("Italy");
    case 'S': return T("Spain");
    case 'H': return T("Netherlands");
    case 'U': return T("Australia");
    case 'O': return T("International");
    default: return nullptr;
    }
}

bool StatFile(const std::string& path, u64& size, u64& mtime)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return false;
    size = (u64)st.st_size;
    mtime = (u64)st.st_mtime;
    return true;
}

}

Library::Library(RomInfoCache& roms, UiFont& font, Config& config, const std::string& startDir)
    : Roms(roms), Font(font), Cfg(config)
{
    PsmReady = R_SUCCEEDED(psmInitialize());
    LoadRecent();
    BuildRecentItems();
    // The card's root when the remembered folder cannot be opened, so that
    // the list never starts without a folder.
    if (!OpenDir(startDir) && !(Archive::IsZipName(startDir) && OpenDir(ParentOf(startDir))) &&
        startDir != "sdmc:/")
        OpenDir("sdmc:/");
}

Library::~Library()
{
    // Each step logged: see the shutdown in main.cpp.
    LogPrint("exit: library: icons\n");
    ClearItems(GameItems);
    ClearItems(RecentItems);
    LogPrint("exit: library: psmExit\n");
    if (PsmReady)
        psmExit();
}

void Library::ClearItems(std::vector<Item>& items)
{
    for (Item& item : items)
        UiRender::DeleteTexture(item.Icon);
    items.clear();
}

bool Library::OpenDir(std::string dir)
{
    if (Archive::IsZipName(dir) && FileExists(dir))
        return OpenZip(dir);

    DIR* d = opendir(dir.c_str());
    if (!d)
    {
        LogPrint("library: cannot open \"%s\" (errno %d)\n", dir.c_str(), errno);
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
        if (!isDir && !isZip && !Archive::IsRomName(e->d_name))
            continue;
        Item item;
        item.Name = e->d_name;
        item.Path = JoinPath(dir, item.Name);
        item.IsDir = isDir;
        item.IsZip = isZip;
        items.push_back(std::move(item));
    }
    closedir(d);

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b)
    {
        if (a.IsDir != b.IsDir)
            return a.IsDir;
        return strcasecmp(a.Name.c_str(), b.Name.c_str()) < 0;
    });
    SetGameItems(std::move(items), dir);
    return true;
}

bool Library::OpenZip(const std::string& zip)
{
    Archive::Zip z;
    if (!z.Open(zip))
    {
        LogPrint("library: cannot open \"%s\" as a zip (%s)\n", zip.c_str(), Archive::ErrorName(z.LastError()));
        Message = TF("%s cannot be read as a zip", FileNameOf(zip).c_str());
        return false;
    }
    std::vector<Item> items;
    for (const Archive::Member& m : z.Roms())
    {
        Item item;
        item.Name = m.Name;
        item.Path = Archive::Join(zip, m.Name);
        items.push_back(std::move(item));
    }
    std::sort(items.begin(), items.end(),
              [](const Item& a, const Item& b) { return strcasecmp(a.Name.c_str(), b.Name.c_str()) < 0; });
    SetGameItems(std::move(items), zip);
    return true;
}

void Library::SetGameItems(std::vector<Item> items, const std::string& dir)
{
    // Going back up selects the folder (or zip) we came from.
    const std::string previous = Dir;
    ClearItems(GameItems);
    GameItems = std::move(items);
    Dir = dir;
    Selected[1] = 0;
    for (size_t i = 0; i < GameItems.size(); i++)
    {
        if ((GameItems[i].IsDir || GameItems[i].IsZip) && GameItems[i].Path == previous)
        {
            Selected[1] = (int)i;
            break;
        }
    }

    std::vector<std::string> files;
    size_t dirs = 0, zips = 0;
    for (const Item& item : GameItems)
    {
        dirs += item.IsDir;
        zips += item.IsZip;
        if (!item.IsDir)
            files.push_back(item.Path);
    }
    Roms.Queue(files);
    LogPrint("library: \"%s\": %zu folders, %zu ROMs, %zu zips\n", dir.c_str(), dirs, files.size() - zips, zips);

    Scroll[1] = ScrollTarget[1] = 0;
    if (CurrentPage == Page::Games)
        KeepSelectionVisible();
    Scroll[1] = ScrollTarget[1];
}

void Library::LoadRecent()
{
    Recent.clear();
    FILE* f = fopen(DataPath("recent.txt").c_str(), "r");
    if (!f)
        return;
    char line[1100];
    while (fgets(line, sizeof(line), f) && Recent.size() < kMaxRecent)
    {
        line[strcspn(line, "\r\n")] = '\0';
        char* tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = '\0';
        Recent.push_back({strtoull(line, nullptr, 10), tab + 1});
    }
    fclose(f);
}

void Library::SaveRecent()
{
    FILE* f = fopen(DataPath("recent.txt").c_str(), "w");
    if (!f)
        return;
    for (const RecentEntry& r : Recent)
        fprintf(f, "%llu\t%s\n", (unsigned long long)r.PlayedAt, r.Path.c_str());
    fclose(f);
}

void Library::BuildRecentItems()
{
    ClearItems(RecentItems);
    for (const RecentEntry& r : Recent)
    {
        if (!RomExists(r.Path))
            continue;
        Item item;
        item.Name = FileNameOf(r.Path);
        item.Path = r.Path;
        item.PlayedAt = r.PlayedAt;
        RecentItems.push_back(std::move(item));
    }
    Selected[0] = std::min(Selected[0], std::max(0, (int)RecentItems.size() - 1));
}

void Library::NoteLaunched(const std::string& path)
{
    Recent.erase(std::remove_if(Recent.begin(), Recent.end(),
                                [&](const RecentEntry& r) { return r.Path == path; }),
                 Recent.end());
    Recent.insert(Recent.begin(), {UTCNow(), path});
    if (Recent.size() > kMaxRecent)
        Recent.resize(kMaxRecent);
    SaveRecent();
    BuildRecentItems();
    Selected[0] = 0;
    Scroll[0] = ScrollTarget[0] = 0;
}

void Library::SetSidebar(int index)
{
    SidebarIndex = std::clamp(index, 0, (int)Page::Count - 1);
    CurrentPage = (Page)SidebarIndex;
    if (CurrentPage == Page::Recent)
        BuildRecentItems();
    if (CurrentPage == Page::Firmware)
        Bios = Emulator::CheckBios();
    if (IsListPage())
        KeepSelectionVisible();
}

void Library::Select(int index)
{
    std::vector<Item>& items = ListItems();
    if (items.empty())
    {
        Selected[ListIndex()] = 0;
        return;
    }
    Selected[ListIndex()] = std::clamp(index, 0, (int)items.size() - 1);
    KeepSelectionVisible();
}

void Library::KeepSelectionVisible()
{
    const int li = ListIndex();
    const float view = kRowsBottom - kRowsTop;
    const float top = Selected[li] * kRowStep;
    const float bottom = top + kRowH;
    float& target = ScrollTarget[li];
    if (top < target)
        target = top;
    if (bottom > target + view)
        target = bottom - view;
    const float maxScroll = std::max(0.f, ListItems().size() * kRowStep - 4 - view);
    target = std::clamp(target, 0.f, maxScroll);
}

void Library::Activate(Action& action)
{
    std::vector<Item>& items = ListItems();
    if (items.empty())
        return;
    Item& item = items[Selected[ListIndex()]];
    Message.clear();
    if (item.IsDir)
    {
        OpenDir(item.Path);
    }
    else if (item.IsZip)
    {
        ActivateZip(item, action);
    }
    else
    {
        Launched = item.Path;
        action = Action::Launch;
    }
}

void Library::ActivateZip(const Item& item, Action& action)
{
    // Read now rather than trust the list, which may not know it yet.
    Archive::Zip zip;
    std::vector<Archive::Member> roms;
    if (zip.Open(item.Path))
        roms = zip.Roms();
    if (!zip.IsOpen())
    {
        LogPrint("library: cannot open \"%s\" as a zip (%s)\n", item.Path.c_str(), Archive::ErrorName(zip.LastError()));
        Message = TF("%s cannot be read as a zip", item.Name.c_str());
    }
    else if (roms.empty())
    {
        Message = TF("There are no DS ROMs in %s", item.Name.c_str());
    }
    else if (roms.size() == 1)
    {
        Launched = Archive::Join(item.Path, roms[0].Name);
        action = Action::Launch;
    }
    else
    {
        zip.Close();
        OpenDir(item.Path);
    }
}

void Library::Back()
{
    if (CurrentPage == Page::Games)
    {
        // Up one folder; past folders that cannot be opened, up to the
        // card's root, so that B always leads somewhere.
        std::string from = Dir;
        for (std::string parent = ParentOf(from); parent != from && !parent.empty(); parent = ParentOf(from))
        {
            if (OpenDir(parent))
            {
                Message.clear();
                return;
            }
            from = parent;
        }
        if (Dir.empty() || Dir.find(":/") == std::string::npos)
        {
            // Not a path the list can climb (Log: "library: ..."); start over at the root.
            LogPrint("library: back from \"%s\" to the card's root\n", Dir.c_str());
            if (OpenDir("sdmc:/"))
                return;
        }
    }
    FocusOn = Focus::Sidebar;
}

bool Library::CanBootFirmware() const
{
    return Bios.CanBootFirmware(Cfg.Get(SettingId::Console) == kConsoleDSi);
}

void Library::ActivatePage(Action& action)
{
    switch (CurrentPage)
    {
    case Page::Settings:
        action = Action::OpenSettings;
        break;
    case Page::Firmware:
        if (CanBootFirmware())
            action = Action::BootFirmware;
        break;
    case Page::Exit:
        action = Action::Quit;
        break;
    default:
        break;
    }
}

void Library::OpenGameSettings(Action& action)
{
    std::vector<Item>& items = ListItems();
    if (!IsListPage() || items.empty() || !IsGame(items[Selected[ListIndex()]]) ||
        RomPathOf(items[Selected[ListIndex()]]).empty())
    {
        action = Action::OpenSettings;
        return;
    }
    const Item& item = items[Selected[ListIndex()]];
    SettingsKey = Config::GameKeyForROM(RomPathOf(item));
    SettingsName = DisplayTitle(item);
    action = Action::OpenGameSettings;
}

Library::Action Library::Update(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    // A click when a direction or a page button moves the cursor, or another
    // button does something (an action, or a change on screen); a tapped
    // hint counts as its button. Not for other taps.
    const u64 pressed = down | PendingDown;
    const std::array<int, 6> before = MenuState();
    const Action action = UpdateInput(down, held, touching, touchX, touchY);
    const u64 moves = kUp | kDown | kLeft | kRight | kPageUp | kPageDown;
    const u64 buttons = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y | HidNpadButton_Plus |
                        HidNpadButton_Minus;
    const bool changed = MenuState() != before;
    if (pressed & buttons ? action != Action::None || changed : ((pressed | held) & moves) && changed)
        UiSound::Click();
    return action;
}

std::array<int, 6> Library::MenuState() const
{
    return {(int)FocusOn, SidebarIndex, ListIndex(), Selected[ListIndex()], (int)std::hash<std::string>()(Dir),
            Cfg.Get(SettingId::FileNames)};
}

Library::Action Library::UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    Action action = Action::None;
    down |= PendingDown;
    PendingDown = 0;

    HandleTouch(touching, touchX, touchY, action);
    if (action != Action::None)
        return action;

    if (down & HidNpadButton_Plus)
        return Action::Quit;

    // Directions fire on press, then repeat while held.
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
    {
        RepeatFrames = 0;
    }

    if (down & HidNpadButton_X)
    {
        // A game's own settings from the list, those of all games elsewhere.
        if (FocusOn == Focus::Content)
            OpenGameSettings(action);
        else
            action = Action::OpenSettings;
        return action;
    }

    if (down & HidNpadButton_Minus)
    {
        Cfg.Set(SettingId::FileNames, !Cfg.Get(SettingId::FileNames));
        Cfg.Save();
    }

    if (FocusOn == Focus::Sidebar)
    {
        if (nav & kUp)
            SetSidebar(SidebarIndex - 1);
        else if (nav & kDown)
            SetSidebar(SidebarIndex + 1);

        if (down & (HidNpadButton_A | kRight))
        {
            if (IsListPage())
                FocusOn = Focus::Content;
            else if (down & HidNpadButton_A)
                ActivatePage(action);
            else if (CurrentPage == Page::Settings)
                action = Action::OpenSettings;
        }
        return action;
    }

    if (down & kLeft)
    {
        FocusOn = Focus::Sidebar;
        return action;
    }

    switch (CurrentPage)
    {
    case Page::Recent:
    case Page::Games:
        if (nav & kUp)
            Select(Selected[ListIndex()] - 1);
        else if (nav & kDown)
            Select(Selected[ListIndex()] + 1);
        else if (nav & kPageUp)
            Select(Selected[ListIndex()] - 7);
        else if (nav & kPageDown)
            Select(Selected[ListIndex()] + 7);
        if (down & HidNpadButton_A)
            Activate(action);
        else if (down & HidNpadButton_B)
            Back();
        break;

    default:
        if (down & HidNpadButton_B)
            FocusOn = Focus::Sidebar;
        break;
    }
    return action;
}

void Library::HandleTouch(bool touching, float x, float y, Action& action)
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
        const bool inList = TouchStartX >= kListX && TouchStartX < kListX + kListW &&
                            TouchStartY >= kRowsTop && TouchStartY < kRowsBottom;
        if (inList && IsListPage())
        {
            if (!Dragging && fabsf(y - TouchStartY) > kDragThreshold)
                Dragging = true;
            if (Dragging)
            {
                const int li = ListIndex();
                const float view = kRowsBottom - kRowsTop;
                const float maxScroll = std::max(0.f, ListItems().size() * kRowStep - 4 - view);
                Scroll[li] = std::clamp(Scroll[li] - (y - TouchLastY), 0.f, maxScroll);
                ScrollTarget[li] = Scroll[li];
            }
        }
        TouchLastY = y;
    }
    else if (!touching && TouchWasDown)
    {
        if (!Dragging)
            Tap(TouchStartX, TouchStartY, action);
        Dragging = false;
    }
    TouchWasDown = touching;
}

void Library::Tap(float x, float y, Action& action)
{
    for (const Hint& h : Hints)
    {
        if (x >= h.X && x < h.X + h.W && y >= h.Y && y < h.Y + h.H)
        {
            PendingDown |= h.Button;
            return;
        }
    }

    if (x < kSidebarW && y < kFooterY)
    {
        const int index = (int)floorf((y - kNavTop) / kNavStep);
        if (y >= kNavTop && index >= 0 && index < (int)Page::Count &&
            y - kNavTop - index * kNavStep < kNavH)
        {
            SetSidebar(index);
            FocusOn = IsListPage() ? Focus::Content : Focus::Sidebar;
        }
        return;
    }

    if (StartButton.Contains(x, y) && IsListPage())
    {
        Activate(action);
        return;
    }
    if (SettingsButton.Contains(x, y) && IsListPage())
    {
        FocusOn = Focus::Content;
        OpenGameSettings(action);
        return;
    }
    if ((ExitButton.Contains(x, y) || PageButton.Contains(x, y)) && !IsListPage())
    {
        ActivatePage(action);
        return;
    }

    if (IsListPage() && x >= kListX && x < kListX + kListW && y >= kRowsTop && y < kRowsBottom)
    {
        const int li = ListIndex();
        const float offset = y - kRowsTop + Scroll[li];
        const int index = (int)floorf(offset / kRowStep);
        if (index < 0 || index >= (int)ListItems().size() || offset - index * kRowStep >= kRowH)
            return;
        if (index == Selected[li] && FocusOn == Focus::Content)
            Activate(action);
        else
        {
            FocusOn = Focus::Content;
            Select(index);
        }
        return;
    }
}

void Library::RefreshInfo(Item& item)
{
    if (item.IsDir)
        return;
    const u32 gen = Roms.Generation();
    if (item.HaveInfo && item.InfoGen == gen)
        return;
    RomInfo info;
    if (item.IsZip)
    {
        // The zip's ROM count first; with one ROM, that ROM's details.
        RomInfo zip;
        if (!Roms.Get(item.Path, zip))
            return;
        item.ZipRoms = zip.ZipRoms;
        if (zip.ZipRoms == 1)
        {
            item.Member = Archive::Join(item.Path, zip.ZipFirst);
            if (!Roms.Get(item.Member, info))
                return;
        }
        else
        {
            item.Member.clear();
            info = zip;
        }
    }
    else if (!Roms.Get(item.Path, info))
        return;
    item.InfoGen = gen;
    const bool iconChanged = !item.HaveInfo || memcmp(info.Icon, item.Info.Icon, sizeof(info.Icon)) != 0;
    item.Info = info;
    item.HaveInfo = true;
    if (iconChanged || !item.Icon.Id)
    {
        UiRender::DeleteTexture(item.Icon);
        if (info.HasIcon)
            item.Icon = UiRender::CreateTexture(32, 32, info.Icon, true);
    }
}

void Library::UpdateSelectedFile()
{
    std::vector<Item>& items = ListItems();
    const Item* item = (IsListPage() && !items.empty()) ? &items[Selected[ListIndex()]] : nullptr;
    // A ROM's path, or the folder's: a zip's ROM may become known later.
    const std::string path = !item ? "" : (IsGame(*item) ? RomPathOf(*item) : item->Path);
    if (path == SelectedFile)
        return;
    SelectedFile = path;
    SelectedHasSave = false;
    SelectedSaveSize = SelectedSaveTime = 0;
    if (!path.empty() && IsGame(*item))
        SelectedHasSave = StatFile(SavePathForROM(path), SelectedSaveSize, SelectedSaveTime);
}

void Library::UpdateStatus()
{
    const u64 now = TimeMS();
    if (LastStatusMS && now - LastStatusMS < 1000)
        return;
    LastStatusMS = now;

    TimeCalendarTime cal = {};
    TimeCalendarAdditionalInfo info = {};
    const u64 utc = UTCNow();
    if (utc && R_SUCCEEDED(timeToCalendarTimeWithMyRule(utc, &cal, &info)))
    {
        char text[16];
        snprintf(text, sizeof(text), "%02d:%02d", cal.hour, cal.minute);
        Clock = text;
    }
    if (PsmReady)
    {
        HaveBattery = R_SUCCEEDED(psmGetBatteryChargePercentage(&Battery));
        PsmChargerType charger = PsmChargerType_Unconnected;
        Charging = R_SUCCEEDED(psmGetChargerType(&charger)) && charger != PsmChargerType_Unconnected;
    }
}

std::string Library::GameTitle(const std::string& path, RomInfo* info)
{
    Item item;
    item.Name = FileNameOf(path);
    item.Path = path;
    item.HaveInfo = Roms.Get(path, item.Info);
    if (info)
        *info = item.HaveInfo ? item.Info : RomInfo();
    return DisplayTitle(item);
}

// The first renderable banner title, in the interface's language first,
// then English and the rest (Korean: Korean, Japanese, English, ...); the
// file name when the banner has none we can show. A banner title has the name, with three lines
// a subtitle, and last the publisher ("포켓몬스터\n블랙\nNintendo",
// "리듬 세상\nNintendo"): the lines before the last make the title, joined
// by spaces ("포켓몬스터 블랙"); the last goes to rest.
std::string Library::DisplayTitle(const Item& item, std::string* rest) const
{
    if (rest)
        rest->clear();
    if (item.IsDir || Cfg.Get(SettingId::FileNames))
        return item.Name;
    if (item.HaveInfo && item.Info.Valid)
    {
        // The banner's language of each of ours (Lang.h's order).
        static const int kBannerLanguage[] = {RomInfo::English, RomInfo::Japanese, RomInfo::French,
                                              RomInfo::German,  RomInfo::Italian,  RomInfo::Spanish,
                                              RomInfo::Chinese, RomInfo::Korean};
        static_assert(sizeof(kBannerLanguage) / sizeof(kBannerLanguage[0]) == (size_t)Language::Count,
                      "a banner language per interface language");
        static const int kEnglishOrder[] = {RomInfo::English, RomInfo::French, RomInfo::German, RomInfo::Italian,
                                            RomInfo::Spanish, RomInfo::Japanese, RomInfo::Chinese, RomInfo::Korean};
        static const int kKoreanOrder[] = {RomInfo::Korean, RomInfo::Japanese, RomInfo::English, RomInfo::French,
                                           RomInfo::German, RomInfo::Italian, RomInfo::Spanish, RomInfo::Chinese};
        int order[RomInfo::Languages];
        int count = 0;
        if (UiLanguage() == Language::Korean)
            for (int l : kKoreanOrder)
                order[count++] = l;
        else
        {
            order[count++] = kBannerLanguage[(int)UiLanguage()];
            for (int l : kEnglishOrder)
                if (l != order[0])
                    order[count++] = l;
        }
        for (int i = 0; i < count; i++)
        {
            const std::string& t = item.Info.Titles[order[i]];
            if (t.empty() || !Font.CanRender(t.c_str()))
                continue;
            std::vector<std::string> lines;
            for (size_t start = 0;;)
            {
                const size_t nl = t.find('\n', start);
                std::string line = t.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
                const size_t first = line.find_first_not_of(' ');
                const size_t last = line.find_last_not_of(' ');
                lines.push_back(first == std::string::npos ? "" : line.substr(first, last - first + 1));
                if (nl == std::string::npos)
                    break;
                start = nl + 1;
            }
            std::string publisher;
            if (lines.size() >= 2)
            {
                publisher = lines.back();
                lines.pop_back();
            }
            std::string title;
            for (const std::string& line : lines)
                if (!line.empty())
                    title += (title.empty() ? "" : " ") + line;
            if (title.empty())
                continue;
            if (rest)
                *rest = publisher;
            return title;
        }
    }
    return StripExtension(item.Name);
}

// ---------------------------------------------------------------- drawing

void Library::Render(UiRender& ui)
{
    Font.SetScale(ui.Scale());
    UpdateStatus();

    for (int li = 0; li < 2; li++)
    {
        float& s = Scroll[li];
        const float d = ScrollTarget[li] - s;
        s = fabsf(d) < 0.5f ? ScrollTarget[li] : s + d * 0.35f;
    }
    UpdateSelectedFile();

    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, UiRender::kWidth, UiRender::kHeight, c.Ground);
    StartButton = Box();
    SettingsButton = Box();
    ExitButton = Box();
    PageButton = Box();

    switch (CurrentPage)
    {
    case Page::Recent:
    case Page::Games:
        DrawList(ui);
        DrawDetail(ui);
        break;
    case Page::Firmware:
        DrawFirmware(ui);
        break;
    case Page::Settings:
        DrawSettings(ui);
        break;
    case Page::About:
        DrawAbout(ui);
        break;
    default:
        DrawExit(ui);
        break;
    }
    DrawSidebar(ui);
    DrawFooter(ui);
}

void Library::DrawSidebar(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, kSidebarW, kFooterY, c.Sidebar);

    // The melon.
    if (ui.Logo().Id)
        ui.Image(ui.Logo(), 20, 23, 46, 46);
    else
        ui.Rect(26, 30, 34, 34, c.Accent, 17);
    Font.Draw(ui, 76, 33, "melonDS NX2", 20, c.Ink, FontWeight::Medium);

    for (int i = 0; i < (int)Page::Count; i++)
    {
        const float x = 16, y = kNavTop + i * kNavStep, w = kSidebarW - 32;
        const bool current = i == (int)CurrentPage;
        const bool focused = FocusOn == Focus::Sidebar && i == SidebarIndex;
        if (focused)
        {
            ui.Rect(x, y, w, kNavH, c.Selection, 12);
            ui.Outline(x - 3, y - 3, w + 6, kNavH + 6, c.Accent, 14, 3);
        }
        else if (current)
        {
            ui.Rect(x, y, w, kNavH, c.Active, 12);
        }

        // A small mark per page.
        const u32 ink = current ? c.Accent : c.Dim;
        const float ix = x + 16, iy = y + 14;
        switch ((Page)i)
        {
        case Page::Recent:
            ui.Outline(ix, iy, 20, 20, ink, 10, 2);
            ui.Rect(ix + 9, iy + 5, 2, 6, ink);
            ui.Rect(ix + 9, iy + 10, 5, 2, ink);
            break;
        case Page::Games:
            ui.Rect(ix + 1, iy + 3, 18, 3, ink, 1);
            ui.Rect(ix + 1, iy + 9, 18, 3, ink, 1);
            ui.Rect(ix + 1, iy + 15, 18, 3, ink, 1);
            break;
        case Page::Firmware:
            // A chip.
            ui.Outline(ix + 3, iy + 3, 14, 14, ink, 2, 2);
            ui.Rect(ix + 7, iy + 7, 6, 6, ink, 1);
            ui.Rect(ix, iy + 6, 3, 2, ink);
            ui.Rect(ix, iy + 12, 3, 2, ink);
            ui.Rect(ix + 17, iy + 6, 3, 2, ink);
            ui.Rect(ix + 17, iy + 12, 3, 2, ink);
            break;
        case Page::Settings:
            ui.Outline(ix + 2, iy + 2, 16, 16, ink, 8, 4);
            ui.Rect(ix + 8, iy - 1, 4, 22, ink, 1);
            ui.Rect(ix - 1, iy + 8, 22, 4, ink, 1);
            ui.Rect(ix + 6, iy + 6, 8, 8, focused ? c.Selection : (current ? c.Active : c.Sidebar), 4);
            break;
        case Page::About:
            ui.Outline(ix, iy, 20, 20, ink, 10, 2);
            ui.Rect(ix + 9, iy + 8, 2, 7, ink);
            ui.Rect(ix + 9, iy + 4, 2, 2, ink);
            break;
        default:
            ui.Outline(ix + 1, iy + 2, 18, 18, ink, 9, 2);
            ui.Rect(ix + 7, iy - 1, 6, 8, focused ? c.Selection : (current ? c.Active : c.Sidebar));
            ui.Rect(ix + 9, iy - 1, 2, 9, ink, 1);
            break;
        }
        Font.Draw(ui, x + 50, y + 11, T(kPageNames[i]), 18, current ? c.Accent : c.Ink,
                  current ? FontWeight::Medium : FontWeight::Regular);
    }

    // Clock and battery.
    const float y = kFooterY - 46;
    float x = 30;
    if (!Clock.empty())
        x += Font.Draw(ui, x, y, Clock.c_str(), 18, c.Ink, FontWeight::Medium) + 14;
    if (HaveBattery)
    {
        const float by = y + 6;
        ui.Outline(x, by, 26, 14, c.Ink, 3, 2);
        ui.Rect(x + 27, by + 4, 2, 6, c.Ink, 1);
        const float level = std::clamp(Battery / 100.f, 0.f, 1.f);
        ui.Rect(x + 3, by + 3, 20 * level, 8, Battery <= 15 && !Charging ? c.Warn : c.Ink, 1);
        char pct[16];
        snprintf(pct, sizeof(pct), "%u%%%s", Battery, Charging ? "+" : "");
        Font.Draw(ui, x + 36, y + 1, pct, 16, c.Dim);
    }
}

void Library::DrawIcon(UiRender& ui, const Item& item, float x, float y, float size)
{
    const Palette& c = Theme::Colors();
    if (item.IsDir || (item.IsZip && item.ZipRoms != 1))
    {
        const float s = size / 64.f;
        ui.Rect(x + 6 * s, y + 12 * s, 24 * s, 10 * s, c.Folder, 3 * s);
        ui.Rect(x + 6 * s, y + 18 * s, 52 * s, 36 * s, c.Folder, 5 * s);
        if (item.IsZip)
        {
            // A zipper down the folder.
            for (int i = 0; i < 5; i++)
                ui.Rect(x + (i % 2 ? 33 : 28) * s, y + (22 + i * 6) * s, 4 * s, 3 * s, c.Panel, s);
            ui.Rect(x + 27 * s, y + 46 * s, 10 * s, 6 * s, c.Panel, 2 * s);
        }
        return;
    }
    ui.Rect(x, y, size, size, c.IconTile, size * 0.16f);
    if (item.Icon.Id)
    {
        // Whole steps of the 32-pixel icon keep its pixels even.
        const float inner = floorf(size / 32.f) * 32.f;
        const float off = floorf((size - inner) * 0.5f);
        ui.Image(item.Icon, x + off, y + off, inner, inner);
    }
    else
    {
        // A cartridge outline until the icon has been read.
        const float s = size / 64.f;
        ui.Outline(x + 16 * s, y + 12 * s, 32 * s, 40 * s, c.Faint, 4 * s, 2 * s);
        ui.Rect(x + 22 * s, y + 18 * s, 20 * s, 14 * s, c.Faint, 2 * s);
    }
}

void Library::DrawList(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    std::vector<Item>& items = ListItems();
    const int li = ListIndex();

    const char* title = T(CurrentPage == Page::Recent ? "Recent" : "Games");
    float x = kListX + 28;
    x += Font.Draw(ui, x, 24, title, 24, c.Ink, FontWeight::Medium) + 14;
    std::string count;
    if (CurrentPage == Page::Recent)
        count = TF("%zu played", items.size());
    else
    {
        // Zips with several ROMs count as folders, those that are not games
        // (empty or unreadable) as neither.
        size_t dirs = 0, games = 0;
        for (const Item& i : items)
        {
            dirs += i.IsDir || (i.IsZip && i.ZipRoms >= 2);
            games += IsGame(i) || (i.IsZip && i.ZipRoms == -2);
        }
        count = TF("%zu games \xC2\xB7 %zu folders", games, dirs);
    }
    Font.Draw(ui, x, 30, count.c_str(), 16, c.Dim);

    if (items.empty())
    {
        const char* empty = T(CurrentPage == Page::Recent ? "Games you play show up here."
                                                          : "No folders or DS ROMs here.");
        Font.Draw(ui, kListX + 28, kRowsTop + 16, empty, 18, c.Dim);
        return;
    }

    const float rowX = kListX + 16, rowW = kListW - 32;
    ui.PushClip(kListX, kRowsTop - 6, kListW, kRowsBottom - kRowsTop + 12);
    const int first = std::max(0, (int)(Scroll[li] / kRowStep) - 1);
    for (int i = first; i < (int)items.size(); i++)
    {
        const float y = kRowsTop + i * kRowStep - Scroll[li];
        if (y > kRowsBottom)
            break;
        Item& item = items[i];
        RefreshInfo(item);

        if (i == Selected[li])
        {
            if (FocusOn == Focus::Content)
            {
                ui.Rect(rowX, y, rowW, kRowH, c.Selection, 12);
                ui.Outline(rowX - 3, y - 3, rowW + 6, kRowH + 6, c.Accent, 15, 3);
            }
            else
            {
                ui.Rect(rowX, y, rowW, kRowH, c.Active, 12);
            }
        }

        DrawIcon(ui, item, rowX + 10, y + 6, 64);
        const std::string name = DisplayTitle(item);
        Font.Draw(ui, rowX + 90, y + 12, name.c_str(), 20, c.Ink, FontWeight::Medium, rowW - 104);

        std::string sub;
        if (item.IsDir)
            sub = T("Folder");
        else if (item.IsZip && item.ZipRoms == -2)
            sub = T("Reading\xE2\x80\xA6");
        else if (item.IsZip && item.ZipRoms == -1)
            sub = T("Cannot read this zip");
        else if (item.IsZip && item.ZipRoms == 0)
            sub = T("No DS ROMs in this zip");
        else if (item.IsZip && item.ZipRoms >= 2)
            sub = TF("Zip \xC2\xB7 %d games", item.ZipRoms);
        else if (CurrentPage == Page::Recent)
            sub = TF("Played %s", FormatWhen(item.PlayedAt).c_str());
        else if (item.HaveInfo && item.Info.Valid)
            sub = std::string(item.Info.GameCode) + " \xC2\xB7 " + FormatSize(item.Info.FileSize) +
                  (item.IsZip ? " \xC2\xB7 zip" : "");
        else if (item.HaveInfo)
            sub = T("Not a DS ROM");
        else
            sub = T("Reading\xE2\x80\xA6");
        Font.Draw(ui, rowX + 90, y + 44, sub.c_str(), 15, c.Dim, FontWeight::Regular, rowW - 104);
    }
    ui.PopClip();

    // Scroll position.
    const float view = kRowsBottom - kRowsTop;
    const float content = items.size() * kRowStep;
    if (content > view)
    {
        const float barH = std::max(40.f, view * view / content);
        const float barY = kRowsTop + (view - barH) * (Scroll[li] / (content - view));
        ui.Rect(kListX + kListW - 8, kRowsTop, 4, view, c.Line, 2);
        ui.Rect(kListX + kListW - 8, barY, 4, barH, c.Faint, 2);
    }
}

void Library::DrawButton(UiRender& ui, Box& box, float x, float y, const char* key, const char* label, u32 fill, u32 ink)
{
    label = T(label);
    const float labelW = Font.Measure(label, 18, FontWeight::Medium);
    const float w = 20 + 26 + 10 + labelW + 22;
    const float h = 48;
    ui.Rect(x, y, w, h, fill, h / 2);
    ui.Rect(x + 16, y + 11, 26, 26, ink, 13);
    const float kw = Font.Measure(key, 15, FontWeight::Medium);
    Font.Draw(ui, x + 16 + (26 - kw) / 2, y + 13, key, 15, fill, FontWeight::Medium);
    Font.Draw(ui, x + 52, y + 12, label, 18, ink, FontWeight::Medium);
    box = {x, y, w, h};
}

void Library::DrawDetail(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(kDetailX, 0, kDetailW, kFooterY, c.Panel);

    std::vector<Item>& items = ListItems();
    if (items.empty())
        return;
    Item& item = items[Selected[ListIndex()]];
    RefreshInfo(item);

    const float x = kDetailX + 32, w = kDetailW - 64;
    DrawIcon(ui, item, x, 40, 144);

    // The whole title (with its subtitle), wrapped when it is long; then the
    // publisher.
    std::string rest;
    const std::string title = DisplayTitle(item, &rest);
    float y = Font.DrawWrapped(ui, x, 204, w, title.c_str(), 24, c.Ink, FontWeight::Medium) - 2;
    if (!rest.empty())
    {
        Font.Draw(ui, x, y, rest.c_str(), 16, c.Dim, FontWeight::Regular, w);
        y += 26;
    }
    // The file; for a ROM in a zip, "pack.zip › Game.nds".
    const std::string& romPath = RomPathOf(item);
    std::string file = item.Name, zipPath, inner;
    if (IsGame(item) && Archive::Split(romPath, zipPath, inner))
        file = FileNameOf(zipPath) + " \xE2\x80\xBA " + inner;
    Font.Draw(ui, x, y, file.c_str(), 15, c.Dim, FontWeight::Regular, w);
    y += 46;

    const float column = Font.ColumnAfter(
        {T("Type"), T("Game code"), T("Size"), T("Save file"), T("Last played"), T("Settings"), T("GBA slot"),
         T("Games")},
        16, 124);
    // A game's seven rows move closer together under a long title, to end
    // above the buttons.
    const float step = std::min(32.f, (kDetailButtonsY - 8 - y) / 7);
    auto row = [&](const char* label, const std::string& value, u32 ink = 0) {
        Font.Draw(ui, x, y, T(label), 16, c.Dim, FontWeight::Regular, column - 12);
        Font.Draw(ui, x + column, y, value.c_str(), 16, ink ? ink : c.Ink, FontWeight::Regular, w - column);
        y += step;
    };

    if (item.IsDir)
    {
        row("Type", T("Folder"));
        DrawButton(ui, StartButton, x, kDetailButtonsY, "A", "Open", c.Accent, c.AccentInk);
        return;
    }
    if (item.IsZip && item.ZipRoms != 1)
    {
        if (item.ZipRoms == -2)
            row("Type", T("Reading\xE2\x80\xA6"));
        else
        {
            row("Type", T("Zip"));
            row("Size", FormatSize(item.Info.FileSize));
            if (item.ZipRoms >= 0)
                row("Games", std::to_string(item.ZipRoms));
        }
        DrawButton(ui, StartButton, x, kDetailButtonsY, "A", "Open", c.Accent, c.AccentInk);
        return;
    }

    if (item.HaveInfo && item.Info.Valid)
    {
        std::string code = item.Info.GameCode;
        if (const char* region = RegionOf(item.Info.GameCode[3]))
            code += std::string(" (") + region + ")";
        row("Game code", code);
        row("Type", T(item.Info.DSi ? "DSi-enhanced" : "DS"));
        row("Size", FormatSize(item.Info.FileSize));
    }
    else if (item.HaveInfo)
    {
        row("Type", T("Not a DS ROM"));
    }
    else
    {
        row("Type", T("Reading\xE2\x80\xA6"));
    }

    if (SelectedHasSave)
    {
        std::string save = FormatSize(SelectedSaveSize);
        const std::string when = FormatWhen(SelectedSaveTime);
        if (!when.empty())
            save += " \xC2\xB7 " + when;
        row("Save file", save);
    }
    else
    {
        row("Save file", T("None yet"));
    }

    u64 played = item.PlayedAt;
    if (!played)
        for (const RecentEntry& r : Recent)
            if (r.Path == romPath)
                played = r.PlayedAt;
    row("Last played", played ? FormatWhen(played) : T("Never"));
    if (item.HaveInfo && item.Info.Valid)
    {
        const std::string key = Config::GameKey(item.Info.GameCode, romPath);
        row("Settings", T(Cfg.HasGame(key) ? "Its own" : "All games"));

        // What the GBA slot holds when the game starts.
        const int gba = Cfg.Get(SettingId::GbaSlot, key);
        const std::string gbaRom = gba == kGbaGame ? Cfg.GbaRom(key) : "";
        if (Cfg.Get(SettingId::Console, key) == kConsoleDSi)
            row("GBA slot", T("The DSi has no GBA slot."), c.Dim);
        else if (gba != kGbaGame)
            row("GBA slot", GbaSlotLabel(gba, key));
        else if (!gbaRom.empty())
        {
            const std::string name = FileNameOf(gbaRom);
            row("GBA slot", name.substr(0, name.rfind('.'))); // without .gba, to fit
        }
        else
            row("GBA slot", T("Choose a ROM"), c.Warn);
    }

    DrawButton(ui, StartButton, x, kDetailButtonsY, "A", "Start", c.Accent, c.AccentInk);
    DrawButton(ui, SettingsButton, StartButton.X + StartButton.W + 12, kDetailButtonsY, "X", "Settings", c.Chip,
               c.ChipInk);
}

void Library::DrawSettings(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    Font.Draw(ui, kListX + 28, 24, T("Settings"), 24, c.Ink, FontWeight::Medium);

    // What each category holds.
    float y = kRowsTop + 8;
    for (int i = 0; i < (int)SettingCategory::Count; i++)
    {
        Font.Draw(ui, kListX + 28, y, CategoryName((SettingCategory)i), 19, c.Ink, FontWeight::Medium);
        Font.Draw(ui, kListX + 28, y + 28, CategoryHelp((SettingCategory)i), 15, c.Dim);
        y += 66;
    }
    DrawButton(ui, PageButton, kListX + 28, y + 12, "A", "Open settings", c.Accent, c.AccentInk);

    ui.Rect(kDetailX, 0, kDetailW, kFooterY, c.Panel);
    const float x = kDetailX + 32;
    Font.Draw(ui, x, 40, T("Settings"), 22, c.Ink, FontWeight::Medium);
    Font.DrawWrapped(ui, x, 84, kDetailW - 64,
                     T("These settings apply to every game. To give one game settings of its own, select "
                       "it in the list and press X.\nThey are kept in config.ini in the data folder."),
                     16, c.Dim);
}

void Library::DrawFirmware(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const bool dsi = Cfg.Get(SettingId::Console) == kConsoleDSi;
    const bool can = CanBootFirmware();
    Font.Draw(ui, kListX + 28, 24, T(dsi ? "Boot the DSi menu" : "Boot the DS menu"), 24, c.Ink, FontWeight::Medium);

    float y = kRowsTop + 8;
    auto line = [&](const char* label, const std::string& value, bool good) {
        Font.Draw(ui, kListX + 28, y, label, 16, c.Dim);
        Font.Draw(ui, kListX + 240, y, value.c_str(), 16, good ? c.Ink : c.Warn, FontWeight::Regular, kListW - 240 - 28);
        y += 32;
    };
    if (!dsi)
    {
        line("bios9.bin, bios7.bin", T(Bios.DSBios ? "Found" : "Missing"), Bios.DSBios);
        // Found / missing only, as for the other files (the console type
        // stays in BiosStatus::FirmwareDescription for later).
        line("firmware.bin", T(Bios.FirmwareSize ? "Found" : "Missing"), Bios.FirmwareSize != 0);
    }
    else
    {
        const std::string bios = std::string(Bios.DSiBios9File) + ", " + Bios.DSiBios7File;
        line(bios.c_str(), T(Bios.DSiBios ? "Found" : "Missing"), Bios.DSiBios);
        line(Bios.DSiFirmwareFile, T(Bios.DSiFirmware ? "Found" : "Missing"), Bios.DSiFirmware);
        line(Bios.DSiNandFile, T(Bios.DSiNand ? "Found" : "Missing"), Bios.DSiNand);
    }
    Font.Draw(ui, kListX + 28, y + 4, TF("In %s", kDataDir).c_str(), 15, c.Dim);
    y += 48;

    if (can)
        DrawButton(ui, PageButton, kListX + 28, y, "A", "Boot firmware", c.Accent, c.AccentInk);
    else
        Font.DrawWrapped(ui, kListX + 28, y, kListW - 56,
                         TF("Needs %s.", Bios.Missing(dsi).c_str()).c_str(), 16, c.Warn);

    ui.Rect(kDetailX, 0, kDetailW, kFooterY, c.Panel);
    const float x = kDetailX + 32;
    Font.Draw(ui, x, 40, T("Boot firmware"), 22, c.Ink, FontWeight::Medium);
    const std::string about = std::string(T("Boots the DS/DSi firmware. Needs a DS/DSi firmware dump.")) + "\n" +
                              TF("Current setting: %s", dsi ? "DSi" : "DS");
    Font.DrawWrapped(ui, x, 84, kDetailW - 64, about.c_str(), 16, c.Dim);
}

void Library::DrawAbout(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const float x = kListX + 48;
    if (ui.Logo().Id)
        ui.Image(ui.Logo(), x - 4, 44, 72, 72);
    else
        ui.Rect(x, 52, 64, 64, c.Accent, 32);
    Font.Draw(ui, x + 88, 52, "melonDS NX2", 34, c.Ink, FontWeight::Medium);
    // The port's version, then the upstream commit its core is built on.
    const std::string version = MELONDS_NX2_VERSION " (melonDS master " MELONDS_NX2_UPSTREAM ")";
    Font.Draw(ui, x + 88, 100, TF("Version %s, built %s %s", version.c_str(), __DATE__, __TIME__).c_str(), 16, c.Dim);

    float y = 168;
    const float column = Font.ColumnAfter({T("Emulator"), T("Port"), T("JIT recompiler"), T("Settings"), T("Theme"),
                                           T("Text"), T("System fonts"), T("Data folder")},
                                          17, 190);
    auto line = [&](const char* label, const std::string& value) {
        Font.Draw(ui, x, y, T(label), 17, c.Dim);
        Font.Draw(ui, x + column, y, value.c_str(), 17, c.Ink, FontWeight::Regular, UiRender::kWidth - x - column - 48);
        y += 36;
    };
    line("Emulator", T("melonDS by Arisotura and the melonDS team (GPLv3)"));
    line("Port", T("Nintendo Switch 2, built with ounce-devkit"));
    line("JIT recompiler", T(JITAvailable ? "Available" : "Not in this build"));
    line("Settings", std::string(kDataDir) + "/config.ini");
    line("Theme", T(Theme::Dark() ? "Dark, follows System Settings" : "Light, follows System Settings"));
    line("Text", T("Noto Sans (SIL Open Font License 1.1) and the console's fonts"));
    line("System fonts", SystemFonts.empty() ? T("Not checked") : SystemFonts);
    line("Data folder", kDataDir);
}

void Library::DrawExit(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const float x = kListX + 48;
    Font.Draw(ui, x, 220, T("Exit melonDS NX2?"), 30, c.Ink, FontWeight::Medium);
    Font.Draw(ui, x, 270, T("You return to the homebrew menu."), 18, c.Dim);
    DrawButton(ui, ExitButton, x, 320, "A", "Exit", c.Warn, c.AccentInk);
}

void Library::DrawFooter(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, kFooterY, UiRender::kWidth, kFooterH, c.Sidebar);
    ui.Rect(0, kFooterY, UiRender::kWidth, 1, c.Line);

    // What the buttons do here.
    Hints.clear();
    auto add = [&](const char* key, const char* label, u64 button) { Hints.push_back({key, T(label), button, 0, 0, 0, 0}); };
    if (FocusOn == Focus::Sidebar)
    {
        if (CurrentPage == Page::Exit)
            add("A", "Exit", HidNpadButton_A);
        else if (CurrentPage == Page::Firmware)
        {
            if (CanBootFirmware())
                add("A", "Boot", HidNpadButton_A);
        }
        else if (CurrentPage != Page::About)
            add("A", "Open", HidNpadButton_A);
        add("X", "Settings", HidNpadButton_X);
        add("+", "Exit", HidNpadButton_Plus);
    }
    else if (IsListPage())
    {
        std::vector<Item>& items = ListItems();
        const bool rom = !items.empty() && IsGame(items[Selected[ListIndex()]]);
        if (!items.empty())
            add("A", rom ? "Start" : "Open", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        add("X", rom ? "Game settings" : "Settings", HidNpadButton_X);
        add("\xE2\x88\x92", Cfg.Get(SettingId::FileNames) ? "Titles" : "File names", HidNpadButton_Minus);
        add("+", "Exit", HidNpadButton_Plus);
    }
    else
    {
        add("B", "Back", HidNpadButton_B);
    }

    // Laid out from the right.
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

    // Left: a message, or where we are.
    std::string left;
    u32 color = c.Dim;
    if (!Message.empty())
    {
        left = Message;
        color = c.Warn;
    }
    else if (CurrentPage == Page::Games)
        left = Dir;
    else if (CurrentPage == Page::Recent)
        left = T("Recently played games");
    else if (CurrentPage == Page::Settings)
        left = T("Settings for every game");
    else if (CurrentPage == Page::Firmware)
        left = T("The console's own menu, without a game");
    Font.Draw(ui, 28, kFooterY + 17, left.c_str(), 16, color, FontWeight::Regular, std::max(0.f, right - 28 - 16));
}

}

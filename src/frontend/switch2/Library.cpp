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
#include <unordered_map>

#include <switch.h>

#include "version.h"

#include "Archive.h"
#include "Config.h"
#include "GbaAuto.h"
#include "Log.h"
#include "Lang.h"
#include "Network.h"
#include "SaveStates.h"
#include "SettingsUi.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"
#include "UiSound.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// Layout, in logical pixels: landscape (1280x720), then portrait.
constexpr float kSidebarW = 252;
constexpr float kListW = 568;
constexpr float kRowH = 76;
constexpr float kRowStep = 80;
constexpr float kNavTop = 96;
constexpr float kNavStep = 56;
constexpr float kNavH = 48;

constexpr float kTallHeaderH = 60;
constexpr float kTallNavH = 80;
constexpr float kTabH = 66;
constexpr float kTabsX = 14; // both sides
constexpr float kTabGap = 4;
constexpr float kTallPanelH = 378; // leaves eight whole rows
constexpr float kTallWhereH = 38; // its first line, the folder

// Held directions repeat after kRepeatDelay frames, then every kRepeatRate.
constexpr int kRepeatDelay = 15;
constexpr int kRepeatRate = 5;

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight;
constexpr u64 kPageUp = HidNpadButton_L;
constexpr u64 kPageDown = HidNpadButton_R;

constexpr size_t kMaxRecent = 30;

// The search: the time a frame for looking through folders, and the pause
// between two lists while more is found.
constexpr u64 kSearchStepUS = 8000;
constexpr u64 kSearchListMS = 400;

constexpr u64 kToastMS = 7000;
constexpr u64 kToastFadeMS = 300;

// UiIcons::ArrowLeft and ArrowRight, as the key of a hint.
const char* kSideways = "\xEF\xA3\x81\xEF\xA2\xBF"; // U+F8C1, U+F8BF

const char* kPageNames[] = {"Recent", "Favorites", "Games", "Boot firmware", "Wireless", "Settings", "About"};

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

Library::Library(RomInfoCache& roms, UiFont& font, Config& config, ReleaseFeed& releases, Updater& updater,
                 const std::string& startDir)
    : Roms(roms), Font(font), Cfg(config), Marked(DataPath("favorites.txt")), Feed(releases), Installer(updater),
      Notes(font, releases), AchList(font), Wireless(font, config)
{
    PsmReady = R_SUCCEEDED(psmInitialize());
    Marked.Load();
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
    ClearItems(FavoriteItems);
    UiRender::DeleteTexture(PlacePicture);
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
    SetGameItems(std::move(items), zip);
    return true;
}

void Library::SetGameItems(std::vector<Item> items, const std::string& dir)
{
    const std::string previous = Dir;
    ClearItems(GameItems);
    GameItems = std::move(items);
    Dir = dir;
    Query.clear();
    Finder.Stop();
    Candidates.clear();
    UnknownCandidates = 0;
    Selected[1] = 0;
    Scroll[1] = ScrollTarget[1] = 0;
    MakeKeys(1);
    SortItems(1, true);
    SelectPath(previous); // going back up: the folder (or zip) we came from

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
}

bool Library::SelectPath(const std::string& path)
{
    const auto it = std::find_if(GameItems.begin(), GameItems.end(), [&](const Item& item) { return item.Path == path; });
    if (it == GameItems.end())
        return false;
    Selected[1] = (int)(it - GameItems.begin());
    KeepSelectionVisible(1);
    Scroll[1] = ScrollTarget[1];
    return true;
}

// ----------------------------------------------------------------- order

bool Library::MakeKeys(int list)
{
    Order& order = Orders[list];
    order.NamesShown = Cfg.Get(SettingId::FileNames) | (int)UiLanguage() << 1;
    order.KeysGen = Roms.Generation();
    order.KeysMissing = false;
    for (Item& item : Items(list))
    {
        if (item.KeyKnown)
            continue;
        std::string title;
        item.KeyKnown = true;
        if (!item.IsDir && !Cfg.Get(SettingId::FileNames))
        {
            // Also what a zip is, as RefreshInfo has it.
            if (item.IsZip)
                item.KeyKnown = Roms.Look(item.Path, [&](const RomInfo& zip)
                                          {
                                              item.ZipRoms = zip.ZipRoms;
                                              item.Member = zip.ZipRoms == 1 ? Archive::Join(item.Path, zip.ZipFirst) : "";
                                          });
            if (item.KeyKnown && (!item.IsZip || item.ZipRoms == 1))
                item.KeyKnown = Roms.Look(RomPathOf(item), [&](const RomInfo& info) { title = BannerTitle(info); });
        }
        item.Key = TitleText::Fold(!title.empty() ? title : item.IsDir ? item.Name : StripExtension(item.Name));
        order.KeysMissing |= !item.KeyKnown;
    }
    return !order.KeysMissing;
}

void Library::SortItems(int list, bool stayOnTop)
{
    std::vector<Item>& items = Items(list);
    if (items.empty())
        return;
    const int before = std::clamp(Selected[list], 0, (int)items.size() - 1);
    const std::string at = items[before].Path;
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b)
    {
        if (a.IsDir != b.IsDir)
            return a.IsDir;
        if (const int order = TitleText::Compare(a.Key, b.Key))
            return order < 0;
        const int names = strcasecmp(a.Name.c_str(), b.Name.c_str());
        return names ? names < 0 : a.Path < b.Path;
    });
    if (stayOnTop && before == 0)
        return;
    // The row stays where it is on the screen.
    for (size_t i = 0; i < items.size(); i++)
    {
        if (items[i].Path != at)
            continue;
        Selected[list] = (int)i;
        const float moved = ((int)i - before) * kRowStep;
        Scroll[list] = std::clamp(Scroll[list] + moved, 0.f, MaxScroll(list));
        ScrollTarget[list] += moved;
        KeepSelectionVisible(list);
        break;
    }
}

void Library::KeepInOrder()
{
    const int names = Cfg.Get(SettingId::FileNames) | (int)UiLanguage() << 1;
    for (int list = 1; list < kLists; list++)
    {
        if (Orders[list].NamesShown != names)
        {
            for (Item& item : Items(list))
                item.KeyKnown = false;
            MakeKeys(list);
            SortItems(list, false);
        }
        else if (Orders[list].KeysMissing && Orders[list].KeysGen != Roms.Generation() && MakeKeys(list))
            SortItems(list, true); // once, when all are there: the list does not jump about
    }
}

// ---------------------------------------------------------------- search

void Library::Search(const std::string& text)
{
    const TitleText::Words words(text);
    if (words.Empty())
        return;
    if (CurrentPage != Page::Games)
        SetSidebar((int)Page::Games);
    CloseAchievements();
    if (!Searching())
    {
        BeforeSearch = GameItems.empty() ? "" : GameItems[Selected[1]].Path;
        Candidates.clear();
        UnknownCandidates = 0;
        if (Archive::IsZipName(Dir) && FileExists(Dir))
        {
            for (const Item& item : GameItems)
                Candidates.push_back({item.Path, {}, {}});
            UnknownCandidates = Candidates.size();
        }
        else
            Finder.Start(Dir);
    }
    Query = text;
    QueryWords = words;
    QueryLetters = TitleText::Letters(text);
    for (Candidate& c : Candidates)
        c.Shown = false;
    ClearItems(GameItems);
    Orders[1].KeysMissing = false;
    Selected[1] = 0;
    Scroll[1] = ScrollTarget[1] = 0;
    FocusOn = Focus::Content;
    HaveBackPage = false;
    Message.clear();
    Touch.Interrupt();
    SearchGen = Roms.Generation() - 1; // look at all of them
    FoundNew = false;
    FoundMS = TimeMS();
    StepSearch();
}

// What is known of a candidate; that it is a zip may bring more of them.
void Library::Learn(size_t index)
{
    const std::string path = Candidates[index].Path;
    std::string rom = path;
    if (!Archive::IsMember(path) && Archive::IsZipName(path))
    {
        int roms = 0;
        if (!Roms.Look(path, [&](const RomInfo& zip)
                       {
                           roms = zip.ZipRoms;
                           rom = roms == 1 ? Archive::Join(path, zip.ZipFirst) : "";
                       }))
            return;
        if (roms != 1)
        {
            Candidates[index].Known = Candidates[index].NoGame = true;
            UnknownCandidates--;
            Archive::Zip zip;
            if (roms < 1 || !zip.Open(path))
                return;
            std::vector<std::string> members;
            for (const Archive::Member& m : zip.Roms())
                members.push_back(Archive::Join(path, m.Name));
            Roms.Queue(members);
            for (std::string& member : members)
                Candidates.push_back({std::move(member), {}, {}});
            UnknownCandidates += members.size();
            return;
        }
    }

    // Its file name can be looked through at once.
    Candidate& c = Candidates[index];
    if (c.Texts.empty())
        c.Texts.push_back(TitleText::Letters(StripExtension(FileNameOf(path))));
    if (!Roms.Look(rom, [&](const RomInfo& info)
                   {
                       for (const std::string& title : info.Titles)
                           if (!title.empty())
                               c.Texts.push_back(TitleText::Letters(title));
                       c.Code = TitleText::Letters(info.GameCode);
                   }))
        return;
    c.Known = true;
    UnknownCandidates--;
}

void Library::StepSearch()
{
    if (!Searching())
        return;
    if (Finder.Busy())
    {
        std::vector<std::string> found;
        Finder.Step(kSearchStepUS, found);
        Roms.Queue(found);
        for (std::string& path : found)
            Candidates.push_back({std::move(path), {}, {}});
        UnknownCandidates += found.size();
        if (!found.empty())
            SearchGen = Roms.Generation() - 1;
    }
    if (const u32 gen = Roms.Generation(); gen != SearchGen)
    {
        SearchGen = gen;
        for (size_t i = 0; i < Candidates.size(); i++)
        {
            if (!Candidates[i].Known)
            {
                Learn(i);
                FoundNew |= Candidates[i].Known && Candidates[i].Shown; // its title may be another one now
            }
            Candidate& c = Candidates[i];
            if (c.Shown || c.NoGame || c.Texts.empty())
                continue;
            c.Shown = QueryWords.In(c.Texts) || (QueryLetters.size() == 4 && c.Code == QueryLetters);
            FoundNew |= c.Shown;
        }
    }
    if (!FoundNew || (StillSearching() && TimeMS() - FoundMS < kSearchListMS))
        return;

    // The list again, with the items it has.
    FoundNew = false;
    FoundMS = TimeMS();
    std::unordered_map<std::string, size_t> have;
    for (size_t i = 0; i < GameItems.size(); i++)
        have[GameItems[i].Path] = i;
    const size_t before = GameItems.size();
    for (const Candidate& c : Candidates)
    {
        if (!c.Shown)
            continue;
        if (const auto it = have.find(c.Path); it != have.end())
        {
            if (it->second < before)
                GameItems[it->second].KeyKnown = false;
            continue;
        }
        Item item;
        item.Name = FileNameOf(c.Path);
        item.Path = c.Path;
        item.IsZip = !Archive::IsMember(c.Path) && Archive::IsZipName(c.Path);
        have[item.Path] = GameItems.size();
        GameItems.push_back(std::move(item));
    }
    MakeKeys(1);
    SortItems(1, true);
}

void Library::LeaveSearch()
{
    // The game it is on, when it is in this folder too; else where the
    // player was before.
    const std::string at = GameItems.empty() ? "" : GameItems[Selected[1]].Path, before = BeforeSearch;
    ClearItems(GameItems);
    Selected[1] = 0;
    Query.clear();
    Finder.Stop();
    if (OpenDir(Dir) && !SelectPath(at))
        SelectPath(before);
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

void Library::BuildFavoriteItems()
{
    if (!FavoritesOld)
        return;
    FavoritesOld = false;
    const u64 start = TimeUS();
    const std::string at = FavoriteItems.empty() ? "" : FavoriteItems[Selected[2]].Path;
    ClearItems(FavoriteItems);
    std::vector<std::string> files;
    for (const std::string& path : Marked.All())
    {
        if (!RomExists(path))
            continue;
        Item item;
        item.Name = FileNameOf(path);
        item.Path = path;
        FavoriteItems.push_back(std::move(item));
        files.push_back(path);
    }
    Roms.Queue(files);
    MakeKeys(2);
    SortItems(2, true);
    const auto it = std::find_if(FavoriteItems.begin(), FavoriteItems.end(), [&](const Item& i) { return i.Path == at; });
    Selected[2] = it != FavoriteItems.end() ? (int)(it - FavoriteItems.begin())
                                            : std::clamp(Selected[2], 0, std::max(0, (int)FavoriteItems.size() - 1));
    KeepSelectionVisible(2);
    Scroll[2] = ScrollTarget[2];
    LogPrint("library: %zu favorites, %zu of them on the card, in %.1f ms\n", Marked.All().size(), FavoriteItems.size(),
             (TimeUS() - start) / 1000.0);
}

void Library::ToggleFavorite()
{
    std::vector<Item>& items = ListItems();
    if (items.empty() || !IsGame(items[Selected[ListIndex()]]) || RomPathOf(items[Selected[ListIndex()]]).empty())
        return;
    Message.clear();
    if (Marked.Toggle(RomPathOf(items[Selected[ListIndex()]])))
        FavoritesOld = true;
    else
        Message = T("The favorites could not be saved");
}

void Library::NoteLaunched(const std::string& path)
{
    CloseAchievements();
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
    const Page before = CurrentPage;
    CurrentPage = (Page)SidebarIndex;
    HaveBackPage = false;
    CloseAchievements();
    if (before == Page::Wireless && CurrentPage != Page::Wireless)
        Wireless.Hide();
    else if (before != Page::Wireless && CurrentPage == Page::Wireless)
        Wireless.Show();
    if (CurrentPage == Page::Recent)
        BuildRecentItems();
    if (CurrentPage == Page::Favorites)
        BuildFavoriteItems();
    if (CurrentPage == Page::Firmware)
        Bios = Emulator::CheckBios();
    if (IsListPage())
        KeepSelectionVisible();
}

void Library::ShowSettings(int category)
{
    if (CurrentPage != Page::Settings)
    {
        const Page page = CurrentPage;
        SetSidebar((int)Page::Settings);
        HaveBackPage = true;
        BackPage = page;
        BackFocus = FocusOn;
    }
    FocusOn = Focus::Content;
    CategoryIndex = std::clamp(category, 0, (int)SettingCategory::Count - 1);
    Touch.IgnoreTouch(); // a finger that is down belongs to what was there
}

void Library::LeaveSettings()
{
    FocusOn = Focus::Sidebar;
    if (!HaveBackPage)
        return;
    SetSidebar((int)BackPage);
    FocusOn = BackFocus;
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

float Library::MaxScroll(int list) const
{
    const size_t count = Items(list).size();
    return std::max(0.f, count * kRowStep - (kRowStep - kRowH) - Layout().Rows.H);
}

void Library::KeepSelectionVisible(int list)
{
    const float view = Layout().Rows.H;
    const float top = Selected[list] * kRowStep;
    const float bottom = top + kRowH;
    float& target = ScrollTarget[list];
    Touch.Stop();
    if (top < target)
        target = top;
    if (bottom > target + view)
        target = bottom - view;
    target = std::clamp(target, 0.f, MaxScroll(list));
}

void Library::SetTurn(int turn)
{
    if (turn == Turn)
        return;
    const bool reshaped = (turn ^ Turn) & 1;
    Turn = turn;
    Touch.Interrupt();
    // Between landscape and portrait the lists have another height.
    for (int li = 0; reshaped && li < kLists; li++)
    {
        KeepSelectionVisible(li);
        Scroll[li] = ScrollTarget[li];
    }
    if (reshaped && AtAchievements())
    {
        FitAchievements();
        AchList.Scroll = AchList.ScrollTarget;
    }
}

Library::Shape Library::Layout() const
{
    Shape s;
    s.Tall = Turn & 1;
    if (!s.Tall)
    {
        s.W = UiRender::kWidth;
        s.H = UiRender::kHeight;
        s.Footer = {0, s.H - 56, s.W, 56};
        s.WhereY = s.Footer.Y + 17;
        s.Nav = {0, 0, kSidebarW, s.Footer.Y};
        s.TitleY = 24;
        s.Rows = {kSidebarW, 80, kListW, s.Footer.Y - 8 - 80};
        const float panelX = kSidebarW + kListW;
        s.Panel = {panelX, 0, s.W - panelX, s.Footer.Y};
        s.ButtonsY = 580;
        return s;
    }
    s.W = UiRender::kHeight;
    s.H = UiRender::kWidth;
    s.Footer = {0, s.H - 56, s.W, 56};
    s.HeaderH = kTallHeaderH;
    s.Nav = {0, s.Footer.Y - kTallNavH, s.W, kTallNavH};
    s.TitleY = s.HeaderH + 14;
    s.Panel = {0, s.Nav.Y - kTallPanelH, s.W, kTallPanelH};
    s.WhereY = s.Panel.Y + 9;
    const float top = s.HeaderH + 62;
    s.Rows = {0, top, s.W, s.Panel.Y - 8 - top};
    s.ButtonsY = s.Nav.Y - 18 - 48;
    return s;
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

void Library::EnterContent()
{
    FocusOn = Focus::Content;
    if (CurrentPage == Page::About)
    {
        Message.clear(); // it would be over the notes in portrait
        Touch.Stop();
        Notes.Open();
    }
}

ReleaseNotes::Area Library::NotesArea() const
{
    const Shape g = Layout();
    const float bottom = (g.Tall ? g.Nav.Y : g.Footer.Y) - 8;
    return {g.Rows.X + 28, g.Rows.Y, g.W - g.Rows.X - (g.Tall ? 28 + 12 : 28 + 16), bottom - g.Rows.Y};
}

// ---------------------------------------------------------- achievements

void Library::OpenAchievements()
{
    const std::vector<Item>& items = ListItems();
    if (!IsListPage() || items.empty())
        return;
    const Item& item = items[Selected[ListIndex()]];
    if (!IsGame(item) || RomPathOf(item).empty())
        return;
    AchRom = RomPathOf(item);
    AchKey = Config::GameKeyForROM(AchRom);
    AchTitle = DisplayTitle(item);
    Achievements::List list;
    list.State = Achievements::GameState::Loading;
    SetAchievements(std::move(list)); // until there is an answer
    Message.clear();
    Touch.Interrupt();
}

void Library::CloseAchievements()
{
    if (!AtAchievements())
        return;
    AchRom.clear();
    AchList.Set({});
    Touch.Interrupt();
}

void Library::SetAchievements(Achievements::List list)
{
    if (!AtAchievements())
        return;
    // What the server says comes over what was on the card.
    const bool keep = AchList.Usable();
    AchList.Set(std::move(list), keep);
    FitAchievements();
}

std::string Library::AchBlock() const
{
    if (Cfg.Get(SettingId::Console, AchKey) == kConsoleDSi)
        return T("There are no achievements in DSi mode.");
    if (Cfg.Get(SettingId::Achievements, AchKey))
        return "";
    return T(Cfg.Overrides(SettingId::Achievements, AchKey)
                 ? "Achievements are off for this game. Switch them on in its settings (X) under RetroAchievements."
                 : "Achievements are off. Switch them on under Settings > RetroAchievements in the main menu.");
}

Library::Box Library::AchArea() const
{
    // In portrait the summary has a line of its own above them.
    const Shape g = Layout();
    const float top = g.Rows.Y + (g.Tall ? 24 : 0), bottom = (g.Tall ? g.Nav.Y : g.Footer.Y) - 8;
    return {g.Rows.X + 16, top, g.W - g.Rows.X - 32, bottom - top};
}

void Library::FitAchievements(float scale)
{
    const Box area = AchArea();
    AchList.Fit(area.W, scale);
    AchList.SetView(area.H);
}

void Library::CheckForUpdates()
{
    if (!Cfg.Get(SettingId::CheckUpdates))
        return;
    TellNew = true;
    Feed.Refresh();
}

void Library::LookForNewVersion()
{
    const ReleaseFeed::View view = Feed.Look();
    if (view.Latest != Latest)
    {
        Latest = view.Latest;
        NewVersion = Latest && Updater::IsNewer(*Latest) ? Latest.get() : nullptr;
        if (NewVersion)
            LogPrint("update: version %s is there\n", NewVersion->Version.c_str());
    }
    if (!TellNew || view.Loading)
        return;
    // Nothing about a question that failed: the notes say why when they are
    // opened.
    TellNew = false;
    if (NewVersion && view.Failed == ReleaseFeed::Problem::None && !AtNotes())
        ShowToast(TF("Version %s is available", NewVersion->Version.c_str()),
                  std::string(T("About")) + " > " + T("Check for updates"));
}

void Library::AskInstall()
{
    Prompt = Question();
    Prompt.Open = true;
    PromptIs = PromptKind::Install;
    Prompt.Title = TF("Install version %s?", NewVersion->Version.c_str());
    Prompt.Text = TF("The app is downloaded from GitHub (%d MB) and then starts again by itself. Your games, saves "
                     "and settings stay as they are.",
                     (int)((NewVersion->FileSize + 512 * 1024) / (1024 * 1024)));
    Prompt.Confirm = T("Install");
    Touch.Interrupt();
}

Library::Action Library::UpdateInstall(const Updater::View& update, u64 down)
{
    if (update.Busy())
    {
        if (down & HidNpadButton_B)
            Installer.Cancel();
        return Action::None;
    }
    if (update.Now == Updater::Step::Installed)
        return InstalledShown ? Action::Restart : Action::None;

    const char* text = "";
    switch (update.Failed)
    {
    case Updater::Problem::OwnFile:
        text = T("The app's own file was not found, so it cannot be replaced.");
        break;
    case Updater::Problem::NoRoom:
        text = T("There is not enough free space on the SD card.");
        break;
    case Updater::Problem::WrongFile:
        text = T("The downloaded file is not the one the release names. Try again later.");
        break;
    case Updater::Problem::Card:
        text = T("The new version could not be written to the SD card. Check the card's free space and condition.");
        break;
    default:
        text = T("The download did not finish. Check the internet connection and try again.");
        break;
    }
    Installer.Forget();
    ShowNotice(T("The update was not installed"), text);
    return Action::None;
}

bool Library::AtLastRow() const
{
    if (CurrentPage == Page::About || AtAchievements())
        return false; // reading on at the end leads nowhere
    if (CurrentPage == Page::Settings)
        return CategoryIndex + 1 >= (int)SettingCategory::Count;
    return Selected[ListIndex()] + 1 >= (int)Items(ListIndex()).size();
}

void Library::Back()
{
    if (CurrentPage == Page::Games && Searching())
    {
        Message.clear();
        LeaveSearch();
        return;
    }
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
        OpenAllSettings(action);
        break;
    case Page::Firmware:
        if (CanBootFirmware())
            action = Action::BootFirmware;
        break;
    case Page::About:
        EnterContent();
        break;
    default:
        break;
    }
}

void Library::AskExit()
{
    Prompt = Question();
    Prompt.Open = true;
    PromptIs = PromptKind::Exit;
    Prompt.Title = T("Exit melonDS NX2?");
    Prompt.Text = T("You return to the homebrew menu.");
    Prompt.Confirm = T("Exit");
    Touch.Interrupt();
}

void Library::AskResume(const std::string& path, const Resume::Place& place)
{
    Launched = path;
    Message.clear();
    Prompt = Question();
    Prompt.Open = true;
    PromptIs = PromptKind::Resume;
    Prompt.Title = T("Go on where you left off?");
    Prompt.Text = GameTitle(path, nullptr);
    if (const std::string when = FormatWhen(place.ClosedAt); !when.empty())
        Prompt.Text += "\n" + TF("Closed: %s", when.c_str());
    Prompt.Cancel = T("Start over");
    Prompt.Confirm = T("Resume");
    Prompt.Warns = false;
    Prompt.Choice = 1;
    Prompt.Check = T("Do not ask again");
    const bool own = Cfg.Overrides(SettingId::Resume, Config::GameKeyForROM(path)); // as KeepAnswer
    Prompt.CheckNote[0] = T(own ? "This game always starts from the beginning." : "All games always start from the beginning.");
    Prompt.CheckNote[1] = T(own ? "This game always goes on where you left off." : "All games always go on where you left off.");
    KeptNote.clear();
    UiRender::DeleteTexture(PlacePicture);
    if (!place.Picture.empty())
    {
        PlacePicture = UiRender::CreateTexture(SaveStates::kThumbWidth, SaveStates::kThumbHeight, place.Picture.data(), false);
        Prompt.Picture = &PlacePicture;
    }
    Touch.Interrupt();
}

void Library::KeepAnswer(bool resume)
{
    const std::string game = Config::GameKeyForROM(Launched);
    const bool own = Cfg.Overrides(SettingId::Resume, game);
    const int choice = resume ? kResumeAlways : kResumeOff;
    if (own)
        Cfg.SetGame(SettingId::Resume, game, choice);
    else
        Cfg.Set(SettingId::Resume, choice);
    KeptNote = std::string(T("Resume")) + ": " + T(resume ? "Always" : "Off") + " (" +
               (own ? std::string(T("Game settings")) : std::string(T("Settings")) + " > " + T("Emulation")) + ")";
}

void Library::ShowNotice(const std::string& title, const std::string& text)
{
    Prompt = Question();
    Prompt.Open = true;
    PromptIs = PromptKind::Exit;
    Prompt.Title = title;
    Prompt.Text = text;
    Prompt.Cancel = T("OK");
    Touch.Interrupt();
}

void Library::ShowToast(const std::string& text, const std::string& below)
{
    ToastText = text;
    ToastBelow = below;
    ToastStartMS = 0;
    LogPrint("message: %s\n", text.c_str());
}

void Library::OpenAllSettings(Action& action)
{
    if (Layout().Tall)
        ShowSettings(CategoryIndex);
    else
        action = Action::OpenSettings;
}

void Library::OpenGameSettings(Action& action)
{
    std::vector<Item>& items = ListItems();
    if (!IsListPage() || items.empty() || !IsGame(items[Selected[ListIndex()]]) ||
        RomPathOf(items[Selected[ListIndex()]]).empty())
    {
        OpenAllSettings(action);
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
    const std::array<int, 15> before = MenuState();
    const Action action = UpdateInput(down, held, touching, touchX, touchY);
    // Something else comes over the list now. A finger that is down is lifted
    // unseen there, or belongs to that when it is back here.
    if (action != Action::None)
        Touch.IgnoreTouch();
    const u64 moves = kUp | kDown | kLeft | kRight | kPageUp | kPageDown;
    const u64 buttons = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y | HidNpadButton_Plus |
                        HidNpadButton_Minus | HidNpadButton_ZR | HidNpadButton_ZL;
    const bool changed = MenuState() != before;
    if (pressed & buttons ? action != Action::None || changed : ((pressed | held) & moves) && changed)
        UiSound::Click();
    if (!touching) // the row under a finger stays
    {
        StepSearch();
        KeepInOrder();
    }
    return action;
}

std::array<int, 15> Library::MenuState() const
{
    return {(int)FocusOn, SidebarIndex, ListIndex(), Selected[ListIndex()], (int)std::hash<std::string>()(Dir),
            Cfg.Get(SettingId::FileNames), CategoryIndex, (int)Prompt.Open, Prompt.Choice,
            (int)AtAchievements(), AchList.Selected(), (int)std::hash<std::string>()(Query),
            (int)Marked.All().size(), (int)Prompt.Checked, Wireless.MenuState()};
}

Library::Action Library::UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    Action action = Action::None;
    down |= PendingDown;
    PendingDown = 0;

    HandleTouch(touching, touchX, touchY, action);
    if (down)
        Touch.Stop();
    if (action != Action::None)
        return action;

    if (const Updater::View update = Installer.Look(); update.Now != Updater::Step::None)
        return UpdateInstall(update, down);
    if (Prompt.Open)
    {
        const Question::Answer answer = Prompt.Update(down, down);
        if (PromptIs == PromptKind::Resume && !Prompt.Open)
        {
            UiRender::DeleteTexture(PlacePicture);
            if (Prompt.Checked && answer != Question::Answer::Back)
                KeepAnswer(answer == Question::Answer::Yes);
            return answer == Question::Answer::Yes  ? Action::Resume
                   : answer == Question::Answer::No ? Action::StartOver
                                                    : action;
        }
        if (answer != Question::Answer::Yes)
            return action;
        if (PromptIs == PromptKind::Exit)
            return Action::Quit;
        InstalledShown = false;
        if (NewVersion)
            Installer.Start(*NewVersion);
        return action;
    }
    if (down & HidNpadButton_Plus)
    {
        AskExit();
        return action;
    }

    // The pages are a column beside the list, in portrait a row below it: the
    // directions along them, the one into the list, and those that lead from
    // it to them.
    const bool tall = Layout().Tall;
    const u64 previousPage = tall ? kLeft : kUp, nextPage = tall ? kRight : kDown;
    const u64 enter = tall ? kUp : kRight, leave = tall ? kLeft | kRight : kLeft;

    // Directions fire on press, then repeat while held.
    const u64 dirMask = kPageUp | kPageDown | (FocusOn == Focus::Sidebar ? previousPage | nextPage : kUp | kDown);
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
            OpenAllSettings(action);
        return action;
    }

    if (down & HidNpadButton_Minus && !AtAchievements())
    {
        Cfg.Set(SettingId::FileNames, !Cfg.Get(SettingId::FileNames));
        Cfg.Save();
    }

    if (down & HidNpadButton_ZR && CurrentPage == Page::Games && !AtAchievements())
        return Action::AskSearch;

    if (down & HidNpadButton_ZL && IsListPage() && !AtAchievements())
        ToggleFavorite();

    if (FocusOn == Focus::Sidebar)
    {
        if (nav & previousPage)
            SetSidebar(SidebarIndex - 1);
        else if (nav & nextPage)
            SetSidebar(SidebarIndex + 1);

        if (down & (HidNpadButton_A | enter))
        {
            if (HasContent())
                EnterContent();
            else if (down & HidNpadButton_A)
                ActivatePage(action);
            else if (CurrentPage == Page::Settings)
                OpenAllSettings(action);
        }
        return action;
    }

    if (CurrentPage == Page::Wireless)
    {
        // Its own buttons: the directions change values on some of its
        // screens, and lead to the pages from the others.
        if (down & (HidNpadButton_A | HidNpadButton_B))
            Message.clear();
        if (Wireless.Update(down, nav, tall))
        {
            FocusOn = Focus::Sidebar;
            HaveBackPage = false;
        }
        if (std::string m = Wireless.TakeMessage(); !m.empty())
            Message = m;
        return action;
    }

    // In portrait also down from the last row (pressed there, not held since).
    if (down & leave || (tall && (down & kDown) && AtLastRow()))
    {
        FocusOn = Focus::Sidebar;
        HaveBackPage = false; // B is for the page now
        CloseAchievements();
        return action;
    }

    if (AtAchievements())
    {
        if (down & (HidNpadButton_B | HidNpadButton_Y))
            CloseAchievements();
        else if (AchUsable() && nav & (kUp | kDown))
            AchList.Move(nav & kUp ? -1 : 1);
        else if (AchUsable() && nav & (kPageUp | kPageDown))
            AchList.MovePage(nav & kPageUp ? -1 : 1);
        return action;
    }

    const int pageRows = (int)((Layout().Rows.H + kRowStep - kRowH) / kRowStep); // L and R
    switch (CurrentPage)
    {
    case Page::Recent:
    case Page::Favorites:
    case Page::Games:
        if (nav & kUp)
            Select(Selected[ListIndex()] - 1);
        else if (nav & kDown)
            Select(Selected[ListIndex()] + 1);
        else if (nav & kPageUp)
            Select(Selected[ListIndex()] - pageRows);
        else if (nav & kPageDown)
            Select(Selected[ListIndex()] + pageRows);
        if (down & HidNpadButton_A)
            Activate(action);
        else if (down & HidNpadButton_B)
            Back();
        else if (down & HidNpadButton_Y)
            OpenAchievements();
        break;

    case Page::Settings:
        if (nav & kUp)
            CategoryIndex = std::max(0, CategoryIndex - 1);
        else if (nav & kDown)
            CategoryIndex = std::min((int)SettingCategory::Count - 1, CategoryIndex + 1);
        if (down & HidNpadButton_A)
            action = Action::OpenSettingsCategory;
        else if (down & HidNpadButton_B)
            LeaveSettings();
        break;

    case Page::About:
        if (nav & (kUp | kDown))
            Notes.Move(nav & kUp ? -1 : 1);
        else if (nav & (kPageUp | kPageDown))
            Notes.MovePage(nav & kPageUp ? -1 : 1);
        if (down & HidNpadButton_A && Notes.Failed())
            Notes.Retry();
        else if (down & HidNpadButton_A && CanInstall())
            AskInstall();
        else if (down & HidNpadButton_B)
            FocusOn = Focus::Sidebar;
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
    const int li = ListIndex();
    TouchScroll::Area list = {};
    float *scroll = &Scroll[li], *target = &ScrollTarget[li], max = MaxScroll(li);
    const bool window = Prompt.Open || Installer.Look().Now != Updater::Step::None;
    if (AtAchievements())
    {
        const Box area = AchArea();
        if (AchUsable() && !window)
            list = {area.X, area.Y, area.W, area.H};
        scroll = &AchList.Scroll;
        target = &AchList.ScrollTarget;
        max = AchList.MaxScroll();
    }
    else if (IsListPage() && !window)
    {
        const Box rows = Layout().Rows;
        list = {rows.X, rows.Y, rows.W, rows.H};
    }
    else if (AtNotes() && !window)
    {
        const ReleaseNotes::Area area = NotesArea();
        list = {area.X, area.Y, area.W, area.H};
    }
    if (AtNotes())
    {
        scroll = &Notes.Scroll;
        target = &Notes.ScrollTarget;
        max = Notes.MaxScroll();
    }
    if (Touch.Update(touching, x, y, list, scroll, target, max))
        Tap(Touch.StartX, Touch.StartY, action);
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

    if (Installer.Look().Now != Updater::Step::None)
    {
        if (CancelButton.Contains(x, y))
            PendingDown |= HidNpadButton_B;
        return;
    }
    if (Prompt.Open)
    {
        if (Prompt.Tap(x, y))
            PendingDown |= HidNpadButton_A;
        else if (Prompt.OnCheck(x, y))
            PendingDown |= HidNpadButton_Y;
        return;
    }
    if (ToastBox.Contains(x, y))
    {
        ToastText.clear();
        if (!ToastBelow.empty())
        {
            SetSidebar((int)Page::About);
            EnterContent();
        }
        return;
    }
    if (InstallButton.Contains(x, y))
    {
        PendingDown |= HidNpadButton_A;
        return;
    }
    if (SearchButton.Contains(x, y))
    {
        PendingDown |= HidNpadButton_ZR;
        return;
    }
    if (FavoriteButton.Contains(x, y))
    {
        PendingDown |= HidNpadButton_ZL;
        return;
    }

    const Shape g = Layout();
    if (g.Nav.Contains(x, y))
    {
        for (int i = 0; i < (int)Page::Count; i++)
        {
            if (!PageBoxes[i].Contains(x, y))
                continue;
            SetSidebar(i);
            // About shows itself first, and leads back there from its notes.
            FocusOn = HasContent() && CurrentPage != Page::About ? Focus::Content : Focus::Sidebar;
        }
        return;
    }

    if (AtAchievements())
    {
        if (AchUsable())
            AchList.SelectAt(y - AchArea().Y);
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
    if (PageButton.Contains(x, y) && !IsListPage())
    {
        ActivatePage(action);
        return;
    }

    if (CurrentPage == Page::Wireless && g.Rows.Contains(x, y))
    {
        Wireless.Tap(x, y, FocusOn == Focus::Content);
        FocusOn = Focus::Content;
        if (std::string m = Wireless.TakeMessage(); !m.empty())
            Message = m;
        return;
    }

    for (size_t i = 0; i < CategoryBoxes.size(); i++)
    {
        if (!CategoryBoxes[i].Contains(x, y))
            continue;
        FocusOn = Focus::Content;
        CategoryIndex = (int)i;
        action = Action::OpenSettingsCategory;
        return;
    }

    if (IsListPage() && g.Rows.Contains(x, y))
    {
        const int li = ListIndex();
        const float offset = y - g.Rows.Y + Scroll[li];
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
    const bool iconChanged = !item.HaveInfo || info.Animation != item.Info.Animation ||
                             memcmp(info.Icon, item.Info.Icon, sizeof(info.Icon)) != 0;
    item.Info = info;
    item.HaveInfo = true;
    if (iconChanged || !item.Icon.Id)
    {
        UiRender::DeleteTexture(item.Icon);
        if (info.Animation)
            item.Icon = UiRender::CreateTexture(32, 32 * info.Animation->Pictures, info.Animation->Pixels.data(), true);
        else if (info.HasIcon)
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

// The banner's title, or the file name when it has none we can show.
std::string Library::DisplayTitle(const Item& item, std::string* rest) const
{
    if (rest)
        rest->clear();
    if (item.IsDir || Cfg.Get(SettingId::FileNames))
        return item.Name;
    const std::string title = item.HaveInfo ? BannerTitle(item.Info, rest) : "";
    return title.empty() ? StripExtension(item.Name) : title;
}

// The first renderable banner title, in the interface's language first,
// then English and the rest (Korean: Korean, Japanese, English, ...). It
// has the name, with three lines a subtitle, and last the publisher
// ("포켓몬스터\n블랙\nNintendo", "리듬 세상\nNintendo"): the lines before
// the last make the title, joined by spaces ("포켓몬스터 블랙"); the last
// goes to rest.
std::string Library::BannerTitle(const RomInfo& info, std::string* rest) const
{
    if (info.Valid)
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
            const std::string& t = info.Titles[order[i]];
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
    return "";
}

// ---------------------------------------------------------------- drawing

void Library::Render(UiRender& ui)
{
    Font.SetScale(ui.Scale());
    UpdateStatus();
    LookForNewVersion();

    for (int li = 0; li < kLists; li++)
    {
        if (li == ListIndex() && !AtNotes() && !AtAchievements())
            Touch.Step(Scroll[li], ScrollTarget[li], MaxScroll(li));
        else
            TouchScroll::Approach(Scroll[li], ScrollTarget[li]);
    }
    if (AtNotes())
        Touch.Step(Notes.Scroll, Notes.ScrollTarget, Notes.MaxScroll());
    if (AtAchievements())
    {
        FitAchievements(ui.Scale()); // with another number of pixels the text may break elsewhere
        Touch.Step(AchList.Scroll, AchList.ScrollTarget, AchList.MaxScroll());
    }
    UpdateSelectedFile();

    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(0, 0, g.W, g.H, c.Ground);
    StartButton = Box();
    SettingsButton = Box();
    PageButton = Box();
    SearchButton = FavoriteButton = InstallButton = CancelButton = ToastBox = Box();
    CategoryBoxes.clear();

    switch (CurrentPage)
    {
    case Page::Recent:
    case Page::Favorites:
    case Page::Games:
        if (AtAchievements())
        {
            DrawAchievements(ui);
            break;
        }
        DrawList(ui);
        DrawDetail(ui);
        break;
    case Page::Firmware:
        DrawFirmware(ui);
        break;
    case Page::Wireless:
        Wireless.Render(ui, {g.Rows.X, g.Rows.Y, g.Rows.W, g.Rows.H}, g.TitleY, FocusOn == Focus::Content);
        DrawNote(ui, Wireless.NoteTitle().c_str(), Wireless.NoteText().c_str());
        break;
    case Page::Settings:
        if (g.Tall)
            DrawCategories(ui);
        else
            DrawSettings(ui);
        break;
    default:
        if (AtNotes())
        {
            const ReleaseNotes::Area area = NotesArea();
            float right = area.X + area.W;
            if (CanInstall())
            {
                const float w = 78 + Font.Measure(T("Install"), 18, FontWeight::Medium); // DrawButton's
                DrawButton(ui, InstallButton, right - w, g.TitleY - 7, "A", "Install", c.Accent, c.AccentInk);
                right -= w + 16;
            }
            Notes.Render(ui, g.Rows.X + 28, g.TitleY, area, NewVersion ? NewVersion->Version : "", right);
        }
        else
            DrawAbout(ui);
        break;
    }
    if (g.Tall)
    {
        DrawTabs(ui);
        if (!AtNotes() && !AtAchievements()) // they are where it would be
            DrawWhere(ui, g.W - 2 * 28);
        if (CurrentPage != Page::About && !AtAchievements()) // no panel there
            ui.Rect(28, g.Panel.Y + kTallWhereH, g.W - 2 * 28, 1, c.Line);
    }
    else
        DrawSidebar(ui);
    DrawFooter(ui);
    DrawToast(ui);
    if (const Updater::View update = Installer.Look(); update.Busy() || update.Now == Updater::Step::Installed)
        DrawInstall(ui, update);
    if (Prompt.Open)
        Prompt.Render(ui, Font);
}

void Library::DrawToast(UiRender& ui)
{
    if (ToastText.empty())
        return;
    const u64 now = TimeMS();
    if (!ToastStartMS)
        ToastStartMS = now;
    const u64 shown = now - ToastStartMS;
    if (shown >= kToastMS)
    {
        ToastText.clear();
        return;
    }
    // At the end of the list, which is still there in part.
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const float alpha = std::min(1.f, (float)(kToastMS - shown) / kToastFadeMS);
    auto fade = [&](u32 color) { return ((u32)((color >> 24) * alpha) << 24) | (color & 0xFFFFFF); };
    const float most = g.Rows.W - 2 * 24;
    const float w = std::min(most, 2 * 28 + 1 + std::max(Font.Measure(ToastText.c_str(), 18, FontWeight::Medium),
                                                     Font.Measure(ToastBelow.c_str(), 15)));
    const float h = ToastBelow.empty() ? 52 : 74;
    const float x = g.Rows.X + (g.Rows.W - w) / 2, y = g.Rows.Y + g.Rows.H - h - 8;
    ui.Rect(x, y, w, h, fade(c.Chip), ToastBelow.empty() ? 26 : 20);
    Font.Draw(ui, x + 28, y + 13, ToastText.c_str(), 18, fade(c.ChipInk), FontWeight::Medium, w - 2 * 28);
    if (!ToastBelow.empty())
        Font.Draw(ui, x + 28, y + 41, ToastBelow.c_str(), 15, fade(c.ChipInk), FontWeight::Regular, w - 2 * 28);
    ToastBox = {x, y, w, h};
}

void Library::DrawInstall(UiRender& ui, const Updater::View& update)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, ui.Width(), ui.Height(), 0x80000000);
    const float w = 580, h = 236, x = (ui.Width() - w) / 2, y = (ui.Height() - h) / 2 - 20; // Question's
    ui.Rect(x, y, w, h, c.Panel, 20);
    const std::string version = NewVersion ? NewVersion->Version : "";
    Font.Draw(ui, x + 32, y + 28, TF("Installing version %s", version.c_str()).c_str(), 22, c.Ink, FontWeight::Medium,
              w - 64);
    const char* what = update.Now == Updater::Step::Downloading ? "Downloading\xE2\x80\xA6"
                       : update.Now == Updater::Step::Writing   ? "Writing to the SD card\xE2\x80\xA6"
                                                                : "Starting again\xE2\x80\xA6";
    char percent[8];
    snprintf(percent, sizeof(percent), "%d%%", (int)(update.Progress * 100));
    const float percentW = Font.Measure(percent, 16);
    Font.Draw(ui, x + 32, y + 70, T(what), 16, c.Dim, FontWeight::Regular, w - 64 - percentW - 16);
    Font.Draw(ui, x + w - 32 - percentW, y + 70, percent, 16, c.Dim);
    ui.Rect(x + 32, y + 108, w - 64, 8, c.Line, 4);
    ui.Rect(x + 32, y + 108, std::max(8.f, (w - 64) * std::clamp(update.Progress, 0.f, 1.f)), 8, c.Accent, 4);
    if (update.Now == Updater::Step::Installed)
    {
        InstalledShown = true;
        return;
    }
    const float buttonW = 78 + Font.Measure(T("Cancel"), 18, FontWeight::Medium); // DrawButton's
    DrawButton(ui, CancelButton, x + w - 32 - buttonW, y + h - 28 - 48, "B", "Cancel", c.Active, c.Ink);
}

void Library::DrawPageMark(UiRender& ui, Page page, float x, float y, u32 ink, u32 back)
{
    const Palette& c = Theme::Colors();
    switch (page)
    {
    case Page::Recent:
        ui.Outline(x, y, 20, 20, ink, 10, 2);
        ui.Rect(x + 9, y + 5, 2, 6, ink);
        ui.Rect(x + 9, y + 10, 5, 2, ink);
        break;
    case Page::Favorites:
        Font.DrawCentered(ui, x + 10, y + 10, UiIcons::Star, 26, ink);
        break;
    case Page::Games:
        ui.Rect(x + 1, y + 3, 18, 3, ink, 1);
        ui.Rect(x + 1, y + 9, 18, 3, ink, 1);
        ui.Rect(x + 1, y + 15, 18, 3, ink, 1);
        break;
    case Page::Firmware:
        // A chip.
        ui.Outline(x + 3, y + 3, 14, 14, ink, 2, 2);
        ui.Rect(x + 7, y + 7, 6, 6, ink, 1);
        ui.Rect(x, y + 6, 3, 2, ink);
        ui.Rect(x, y + 12, 3, 2, ink);
        ui.Rect(x + 17, y + 6, 3, 2, ink);
        ui.Rect(x + 17, y + 12, 3, 2, ink);
        break;
    case Page::Wireless:
    {
        // Signal bars, in the accent color during a session.
        const u32 bars = Network::InSession() ? c.Accent : ink;
        ui.Rect(x + 1, y + 13, 4, 7, bars, 1);
        ui.Rect(x + 8, y + 8, 4, 12, bars, 1);
        ui.Rect(x + 15, y + 2, 4, 18, bars, 1);
        break;
    }
    case Page::Settings:
        ui.Outline(x + 2, y + 2, 16, 16, ink, 8, 4);
        ui.Rect(x + 8, y - 1, 4, 22, ink, 1);
        ui.Rect(x - 1, y + 8, 22, 4, ink, 1);
        ui.Rect(x + 6, y + 6, 8, 8, back, 4);
        break;
    default:
        ui.Outline(x, y, 20, 20, ink, 10, 2);
        ui.Rect(x + 9, y + 8, 2, 7, ink);
        ui.Rect(x + 9, y + 4, 2, 2, ink);
        if (NewVersion) // a dot: there is something new
        {
            ui.Rect(x + 11, y - 5, 14, 14, back, 7);
            ui.Rect(x + 13, y - 3, 10, 10, c.New, 5);
        }
        break;
    }
}

void Library::DrawStatus(UiRender& ui, float x, float y, bool toLeft)
{
    const Palette& c = Theme::Colors();
    char pct[16];
    snprintf(pct, sizeof(pct), "%u%%%s", Battery, Charging ? "+" : "");
    if (toLeft)
    {
        if (HaveBattery)
            x -= 36 + Font.Measure(pct, 16);
        if (!Clock.empty())
            x -= Font.Measure(Clock.c_str(), 18, FontWeight::Medium) + (HaveBattery ? 14 : 0);
    }
    if (!Clock.empty())
        x += Font.Draw(ui, x, y, Clock.c_str(), 18, c.Ink, FontWeight::Medium) + 14;
    if (HaveBattery)
    {
        const float by = y + 6;
        ui.Outline(x, by, 26, 14, c.Ink, 3, 2);
        ui.Rect(x + 27, by + 4, 2, 6, c.Ink, 1);
        const float level = std::clamp(Battery / 100.f, 0.f, 1.f);
        ui.Rect(x + 3, by + 3, 20 * level, 8, Battery <= 15 && !Charging ? c.Warn : c.Ink, 1);
        Font.Draw(ui, x + 36, y + 1, pct, 16, c.Dim);
    }
}

void Library::DrawSidebar(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(g.Nav.X, g.Nav.Y, g.Nav.W, g.Nav.H, c.Sidebar);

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
        DrawPageMark(ui, (Page)i, x + 16, y + 14, current ? c.Accent : c.Dim,
                     focused ? c.Selection : (current ? c.Active : c.Sidebar));
        Font.Draw(ui, x + 50, y + 11, T(kPageNames[i]), 18, current ? c.Accent : c.Ink,
                  current ? FontWeight::Medium : FontWeight::Regular);
        PageBoxes[i] = {0, y, kSidebarW, kNavH}; // to the edges, for touch
    }

    DrawStatus(ui, 30, g.Nav.H - 46, false);
}

void Library::DrawTabs(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(0, 0, g.W, g.HeaderH, c.Sidebar);
    ui.Rect(0, g.HeaderH - 1, g.W, 1, c.Line);
    if (ui.Logo().Id)
        ui.Image(ui.Logo(), 18, 8, 44, 44);
    else
        ui.Rect(24, 14, 32, 32, c.Accent, 16);
    Font.Draw(ui, 72, 17, "melonDS NX2", 20, c.Ink, FontWeight::Medium);
    DrawStatus(ui, g.W - 24, 18, true);

    ui.Rect(g.Nav.X, g.Nav.Y, g.Nav.W, g.Nav.H, c.Sidebar);
    ui.Rect(0, g.Nav.Y, g.W, 1, c.Line);

    // Each page's mark over its name. The names differ much in length, more
    // so in some languages: what they leave of the width is shared out evenly.
    constexpr float kTextSize = 15;
    constexpr int kCount = (int)Page::Count;
    float names = 0;
    for (const char* name : kPageNames)
        names += Font.Measure(T(name), kTextSize, FontWeight::Medium);
    const float pad = std::max(0.f, (g.W - 2 * kTabsX - (kCount - 1) * kTabGap - names) / kCount);
    const float y = g.Nav.Y + (g.Nav.H - kTabH) / 2;
    float x = kTabsX;
    for (int i = 0; i < kCount; i++)
    {
        const char* name = T(kPageNames[i]);
        const float w = Font.Measure(name, kTextSize, FontWeight::Medium) + pad;
        const bool current = i == (int)CurrentPage;
        const bool focused = FocusOn == Focus::Sidebar && i == SidebarIndex;
        if (focused)
        {
            ui.Rect(x, y, w, kTabH, c.Selection, 12);
            ui.Outline(x - 3, y - 3, w + 6, kTabH + 6, c.Accent, 14, 3);
        }
        else if (current)
        {
            ui.Rect(x, y, w, kTabH, c.Active, 12);
        }
        DrawPageMark(ui, (Page)i, floorf(x + w / 2) - 10, y + 11, current ? c.Accent : c.Dim,
                     focused ? c.Selection : (current ? c.Active : c.Sidebar));
        const FontWeight weight = current ? FontWeight::Medium : FontWeight::Regular;
        Font.Draw(ui, x + (w - Font.Measure(name, kTextSize, weight)) / 2, y + 37, name, kTextSize,
                  current ? c.Accent : c.Ink, weight);
        PageBoxes[i] = {x - kTabGap / 2, g.Nav.Y, w + kTabGap, g.Nav.H};
        x += w + kTabGap;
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
        ui.Picture(item.Icon, item.Info.Animation ? item.Info.Animation->PictureAt(TimeMS()) : 0, x + off, y + off, inner);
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
    const Shape g = Layout();
    const Box& rows = g.Rows;
    std::vector<Item>& items = ListItems();
    const int li = ListIndex();

    // The search, at the title's right.
    float right = rows.X + rows.W - 28;
    if (CurrentPage == Page::Games)
    {
        const char* label = T("Search");
        const float chip = Font.Measure("ZR", 14, FontWeight::Medium) + 14;
        const float w = chip + 8 + Font.Measure(label, 16), bx = right - w, by = g.TitleY + 4;
        ui.Rect(bx, by, chip, 26, c.Chip, 13);
        Font.Draw(ui, bx + 7, by + 3, "ZR", 14, c.ChipInk, FontWeight::Medium);
        Font.Draw(ui, bx + chip + 8, by + 2, label, 16, c.Ink);
        SearchButton = {bx - 12, by - 14, w + 12 + 28, 26 + 28};
        right = bx - 20;
    }

    const char* title = T(CurrentPage == Page::Recent      ? "Recent"
                          : CurrentPage == Page::Favorites ? "Favorites"
                          : Searching()                    ? "Search results"
                                                           : "Games");
    float x = rows.X + 28;
    x += Font.Draw(ui, x, g.TitleY, title, 24, c.Ink, FontWeight::Medium) + 14;
    std::string count;
    if (CurrentPage == Page::Recent)
        count = TF("%zu played", items.size());
    else if (CurrentPage == Page::Favorites)
        count = TF("%zu games", items.size());
    else if (Searching())
        count = (StillSearching() ? T("Searching\xE2\x80\xA6") : TF("%zu found", items.size())) + " \xC2\xB7 " + Query;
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
    Font.Draw(ui, x, g.TitleY + 6, count.c_str(), 16, c.Dim, FontWeight::Regular, std::max(1.f, right - x));

    if (items.empty())
    {
        const char* empty = CurrentPage == Page::Recent      ? "Games you play show up here."
                            : CurrentPage == Page::Favorites ? "Press ZL at a game to add it to this list."
                            : !Searching()                   ? "No folders or DS ROMs here."
                            : StillSearching()               ? ""
                                               : "No games found in this folder or the folders in it.";
        if (*empty)
            Font.DrawWrapped(ui, rows.X + 28, rows.Y + 16, rows.W - 56, T(empty), 18, c.Dim);
        return;
    }

    const float rowX = rows.X + 16, rowW = rows.W - 32;
    ui.PushClip(rows.X, rows.Y - 6, rows.W, rows.H + 12);
    const int first = std::max(0, (int)(Scroll[li] / kRowStep) - 1);
    for (int i = first; i < (int)items.size(); i++)
    {
        const float y = rows.Y + i * kRowStep - Scroll[li];
        if (y > rows.Y + rows.H)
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
        const float star = IsFavorite(item) ? 28 : 0;
        Font.Draw(ui, rowX + 90, y + 12, name.c_str(), 20, c.Ink, FontWeight::Medium, rowW - 104 - star);
        if (star)
            Font.DrawCentered(ui, rowX + rowW - 24, y + 25, UiIcons::Star, 24, c.Folder);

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

    DrawScrollBar(ui, rows.X + rows.W - 8, rows.Y, rows.H, Scroll[li], items.size() * kRowStep);
}

void Library::DrawScrollBar(UiRender& ui, float x, float y, float view, float scroll, float content)
{
    if (content <= view)
        return;
    const Palette& c = Theme::Colors();
    const float barH = std::max(40.f, view * view / content);
    ui.Rect(x, y, 4, view, c.Line, 2);
    ui.Rect(x, y + (view - barH) * (scroll / (content - view)), 4, barH, c.Faint, 2);
}

void Library::DrawAchievements(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const float left = g.Rows.X + 28;
    float right = g.W - 28;
    const float x = left + Font.Draw(ui, left, g.TitleY, T("Achievements"), 24, c.Ink, FontWeight::Medium) + 14;
    if (AchUsable())
    {
        const std::string summary = AchList.Summary();
        if (g.Tall)
            Font.Draw(ui, left, g.TitleY + 36, summary.c_str(), 16, c.Dim, FontWeight::Regular, right - left);
        else
        {
            right -= Font.Measure(summary.c_str(), 16);
            Font.Draw(ui, right, g.TitleY + 6, summary.c_str(), 16, c.Dim);
            right -= 24;
        }
    }
    Font.Draw(ui, x, g.TitleY + 6, AchTitle.c_str(), 16, c.Dim, FontWeight::Regular, std::max(0.f, right - x));

    const Box area = AchArea();
    if (!AchUsable())
    {
        const std::string block = AchBlock();
        Font.DrawWrapped(ui, left, area.Y + 16, std::min(760.f, g.W - 28 - left),
                         (block.empty() ? AchList.Note() : block).c_str(), 18, c.Dim);
        return;
    }
    AchList.Render(ui, area.X, area.Y, FocusOn == Focus::Content && !Prompt.Open);
    DrawScrollBar(ui, area.X + area.W + 6, area.Y, area.H, AchList.Scroll, AchList.ContentHeight());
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

void Library::DrawFavoriteButton(UiRender& ui, float right, float y, bool on)
{
    const Palette& c = Theme::Colors();
    const float chip = Font.Measure("ZL", 14, FontWeight::Medium) + 14;
    const float w = 11 + chip + 6 + 30 + 9, h = 48, x = right - w;
    ui.Rect(x, y, w, h, c.Active, h / 2);
    ui.Rect(x + 11, y + 11, chip, 26, c.Chip, 13);
    Font.Draw(ui, x + 18, y + 14, "ZL", 14, c.ChipInk, FontWeight::Medium);
    // The gold of the folders.
    Font.DrawCentered(ui, x + 11 + chip + 6 + 15, y + h / 2, on ? UiIcons::Star : UiIcons::StarHollow, 32,
                      on ? c.Folder : c.Dim);
    FavoriteButton = {x, y, w, h};
}

void Library::DrawDetail(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(g.Panel.X, g.Panel.Y, g.Panel.W, g.Panel.H, c.Panel);

    std::vector<Item>& items = ListItems();
    if (items.empty())
        return;
    Item& item = items[Selected[ListIndex()]];
    RefreshInfo(item);

    const float margin = g.Tall ? 28 : 32;
    const float x = g.Panel.X + margin, w = g.Panel.W - 2 * margin;
    float column = Font.ColumnAfter(
        {T("Type"), T("Game code"), T("Size"), T("Save file"), T("Last played"), T("Play time"), T("Settings"),
         T("GBA slot"), T("Games")},
        16, 124);

    // The file; for a ROM in a zip, "pack.zip › Game.nds".
    const std::string& romPath = RomPathOf(item);
    std::string file = item.Name, zipPath, inner;
    if (IsGame(item) && Archive::Split(romPath, zipPath, inner))
        file = FileNameOf(zipPath) + " \xE2\x80\xBA " + inner;

    // Its row is there once the game was played.
    PlayTimes::Entry time;
    if (Played && item.HaveInfo && item.Info.Valid)
        time = Played->Of(Config::GameKey(item.Info.GameCode, romPath));
    const bool hasTime = time.Seconds || time.LastAt;

    // A game's rows move closer together under a long title, to end above
    // the buttons.
    float y, step;
    if (g.Tall)
    {
        // Only rows, to leave the height to the list: the two names first,
        // each on two lines when it is long.
        y = g.Panel.Y + kTallWhereH + 13;
        column = std::max(column, Font.ColumnAfter({T("Game name"), T("File name")}, 16, 124));
        constexpr float kLine = 20;
        struct Name
        {
            const char* Label;
            std::string First, Second;
        };
        std::vector<Name> names;
        auto add = [&](const char* label, const std::string& text) {
            bool whole;
            const std::vector<std::string> lines = Font.WrappedLines(w - column, text.c_str(), 16, FontWeight::Regular, &whole);
            const size_t second = lines.size() > 1 ? text.find(lines[1], lines[0].size()) : std::string::npos;
            if (second == std::string::npos)
                names.push_back({label, text, ""});
            else
                names.push_back({label, lines[0], text.substr(second)});
        };
        if (IsGame(item))
        {
            const std::string title = item.HaveInfo ? BannerTitle(item.Info) : "";
            add(T("Game name"), title.empty() ? StripExtension(item.Name) : title);
        }
        add(item.IsDir ? T("Folder") : T("File name"), file);

        float more = 0; // second lines
        for (const Name& name : names)
            more += name.Second.empty() ? 0 : kLine;
        step = std::min(30.f, (g.ButtonsY - 8 - y - more) / (hasTime ? 10 : 9));
        for (const Name& name : names)
        {
            Font.Draw(ui, x, y, name.Label, 16, c.Dim, FontWeight::Regular, column - 12);
            Font.Draw(ui, x + column, y, name.First.c_str(), 16, c.Ink, FontWeight::Regular, w - column);
            if (!name.Second.empty())
                Font.Draw(ui, x + column, y += kLine, name.Second.c_str(), 16, c.Ink, FontWeight::Regular, w - column);
            y += step;
        }
    }
    else
    {
        DrawIcon(ui, item, x, 40, 144);
        // The whole title (with its subtitle), wrapped when it is long; then
        // the publisher.
        std::string rest;
        const std::string title = DisplayTitle(item, &rest);
        y = Font.DrawWrapped(ui, x, 204, w, title.c_str(), 24, c.Ink, FontWeight::Medium) - 2;
        if (!rest.empty())
        {
            Font.Draw(ui, x, y, rest.c_str(), 16, c.Dim, FontWeight::Regular, w);
            y += 26;
        }
        Font.Draw(ui, x, y, file.c_str(), 15, c.Dim, FontWeight::Regular, w);
        y += 46;
        step = std::min(32.f, (g.ButtonsY - 8 - y) / (hasTime ? 8 : 7));
    }
    auto row = [&](const char* label, const std::string& value, u32 ink = 0) {
        Font.Draw(ui, x, y, T(label), 16, c.Dim, FontWeight::Regular, column - 12);
        Font.Draw(ui, x + column, y, value.c_str(), 16, ink ? ink : c.Ink, FontWeight::Regular, w - column);
        y += step;
    };

    if (item.IsDir)
    {
        if (!g.Tall) // there its name's row says so
            row("Type", T("Folder"));
        DrawButton(ui, StartButton, x, g.ButtonsY, "A", "Open", c.Accent, c.AccentInk);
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
        DrawButton(ui, StartButton, x, g.ButtonsY, "A", "Open", c.Accent, c.AccentInk);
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
    if (!played)
        played = time.LastAt; // Recent has only the last kMaxRecent
    row("Last played", played ? FormatWhen(played) : T("Never"));
    if (hasTime)
        row("Play time", FormatPlayTime(time.Seconds));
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

    DrawButton(ui, StartButton, x, g.ButtonsY, "A", "Start", c.Accent, c.AccentInk);
    DrawButton(ui, SettingsButton, StartButton.X + StartButton.W + 12, g.ButtonsY, "X", "Settings", c.Chip,
               c.ChipInk);
    // Beside the icon, where the longest names of the other buttons leave it
    // room; in portrait there is no icon, but width.
    DrawFavoriteButton(ui, g.Panel.X + g.Panel.W - margin, g.Tall ? g.ButtonsY : 40, IsFavorite(item));
}

void Library::DrawNote(UiRender& ui, const char* title, const char* text)
{
    const Palette& c = Theme::Colors();
    const Box panel = Layout().Panel;
    const bool tall = Layout().Tall;
    const float margin = tall ? 28 : 32, y = panel.Y + (tall ? kTallWhereH + 16 : 40);
    ui.Rect(panel.X, panel.Y, panel.W, panel.H, c.Panel);
    Font.Draw(ui, panel.X + margin, y, title, 22, c.Ink, FontWeight::Medium, panel.W - 2 * margin);
    Font.DrawWrapped(ui, panel.X + margin, y + 44, panel.W - 2 * margin, text, 16, c.Dim);
}

void Library::DrawSettings(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const float x = g.Rows.X + 28;
    Font.Draw(ui, x, g.TitleY, T("Settings"), 24, c.Ink, FontWeight::Medium);

    // What each category holds.
    float y = g.Rows.Y + 8;
    for (int i = 0; i < (int)SettingCategory::Count; i++)
    {
        Font.Draw(ui, x, y, CategoryName((SettingCategory)i), 19, c.Ink, FontWeight::Medium);
        Font.Draw(ui, x, y + 28, CategoryHelp((SettingCategory)i), 15, c.Dim);
        y += 66;
    }
    DrawButton(ui, PageButton, x, y + 12, "A", "Open settings", c.Accent, c.AccentInk);

    DrawNote(ui, T("Settings"),
             T("These settings apply to every game. To give one game settings of its own, select "
               "it in the list and press X.\nThey are kept in config.ini in the data folder."));
}

void Library::DrawCategories(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    Font.Draw(ui, g.Rows.X + 28, g.TitleY, T("Settings"), 24, c.Ink, FontWeight::Medium);

    constexpr float kCardH = 66, kCardStep = 74;
    const float x = g.Rows.X + 16, w = g.Rows.W - 32;
    const bool inside = FocusOn == Focus::Content;
    for (int i = 0; i < (int)SettingCategory::Count; i++)
    {
        const float y = g.Rows.Y + i * kCardStep;
        DrawSettingsCard(ui, Font, x, y, w, kCardH, CategoryName((SettingCategory)i), CategoryHelp((SettingCategory)i),
                         c.Ink, c.Dim, inside && i == CategoryIndex);
        CategoryBoxes.push_back({x, y, w, kCardH});
    }

    if (inside)
    {
        const float titleY = g.Panel.Y + kTallWhereH + 16;
        ui.Rect(g.Panel.X, g.Panel.Y, g.Panel.W, g.Panel.H, c.Panel);
        DrawCategoryContents(ui, Font, (SettingCategory)CategoryIndex, 28, titleY, titleY + 38, g.W - 2 * 28, 2,
                             g.Panel.Y + g.Panel.H - 32);
    }
    else
        DrawNote(ui, T("Settings"),
                 T("These settings apply to every game. To give one game settings of its own, select "
                   "it in the list and press X.\nThey are kept in config.ini in the data folder."));
}

void Library::DrawFirmware(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const float x = g.Rows.X + 28;
    const bool dsi = Cfg.Get(SettingId::Console) == kConsoleDSi;
    const bool can = CanBootFirmware();
    Font.Draw(ui, x, g.TitleY, T(dsi ? "Boot the DSi menu" : "Boot the DS menu"), 24, c.Ink, FontWeight::Medium);

    float y = g.Rows.Y + 8;
    auto line = [&](const char* label, const std::string& value, bool good) {
        Font.Draw(ui, x, y, label, 16, c.Dim);
        Font.Draw(ui, x + 212, y, value.c_str(), 16, good ? c.Ink : c.Warn, FontWeight::Regular, g.Rows.W - 240 - 28);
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
    Font.Draw(ui, x, y + 4, TF("In %s", kDataDir).c_str(), 15, c.Dim);
    y += 48;

    if (can)
        DrawButton(ui, PageButton, x, y, "A", "Boot firmware", c.Accent, c.AccentInk);
    else
        Font.DrawWrapped(ui, x, y, g.Rows.W - 56,
                         TF("Needs %s.", Bios.Missing(dsi).c_str()).c_str(), 16, c.Warn);

    const std::string about = std::string(T("Boots the DS/DSi firmware. Needs a DS/DSi firmware dump.")) + "\n" +
                              TF("Current setting: %s", dsi ? "DSi" : "DS");
    DrawNote(ui, T("Boot firmware"), about.c_str());
}

void Library::DrawAbout(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const float x = g.Rows.X + (g.Tall ? 28 : 48);
    const float top = g.Tall ? g.HeaderH + 24 : 44;
    if (ui.Logo().Id)
        ui.Image(ui.Logo(), x - 4, top, 72, 72);
    else
        ui.Rect(x, top + 8, 64, 64, c.Accent, 32);
    Font.Draw(ui, x + 88, top + 8, "melonDS NX2", 34, c.Ink, FontWeight::Medium);
    // The port's version, then the upstream commit its core is built on.
    const std::string version = TF("Version %s, built %s %s", MELONDS_NX2_VERSION " (melonDS master " MELONDS_NX2_UPSTREAM ")",
                                   __DATE__, __TIME__);
    Font.DrawWrapped(ui, x + 88, top + 56, g.W - x - 88 - 28, version.c_str(), 16, c.Dim);

    const float column = Font.ColumnAfter({T("Emulator"), T("Port"), T("JIT recompiler"), T("Settings"), T("Theme"),
                                           T("Text"), T("System fonts"), T("Data folder")},
                                          17, 190);
    // In portrait the values are below their labels, with room to wrap.
    float y = top + 124;
    auto line = [&](const char* label, const std::string& value) {
        if (g.Tall)
        {
            Font.Draw(ui, x, y, T(label), 15, c.Dim);
            y = Font.DrawWrapped(ui, x, y + 23, g.W - 2 * x, value.c_str(), 17, c.Ink) + 18;
            return;
        }
        Font.Draw(ui, x, y, T(label), 17, c.Dim);
        Font.Draw(ui, x + column, y, value.c_str(), 17, c.Ink, FontWeight::Regular, g.W - x - column - 48);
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
    DrawButton(ui, PageButton, x, g.Tall ? g.ButtonsY : y + 20, "A", "Check for updates", c.Accent, c.AccentInk);
    if (NewVersion)
    {
        const float nx = PageButton.X + PageButton.W + 20;
        Font.Draw(ui, nx, PageButton.Y + 13, TF("Version %s is available", NewVersion->Version.c_str()).c_str(), 17, c.New,
                  FontWeight::Medium, g.W - nx - 28);
    }
}

void Library::DrawFooter(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(0, g.Footer.Y, g.Footer.W, g.Footer.H, c.Sidebar);
    ui.Rect(0, g.Footer.Y, g.Footer.W, 1, c.Line);

    // What the buttons do here.
    Hints.clear();
    auto add = [&](const char* key, const char* label, u64 button) { Hints.push_back({key, T(label), button, 0, 0, 0, 0}); };
    const Updater::View update = Installer.Look();
    if (update.Now != Updater::Step::None)
    {
        if (update.Busy())
            add("B", "Cancel", HidNpadButton_B);
    }
    else if (Prompt.Open && Prompt.IsNotice())
        add("A", "OK", HidNpadButton_A);
    else if (Prompt.Open)
    {
        add("A", "Choose", HidNpadButton_A);
        add("B", "Cancel", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Sidebar)
    {
        if (CurrentPage == Page::Firmware)
        {
            if (CanBootFirmware())
                add("A", "Boot", HidNpadButton_A);
        }
        else
            add("A", "Open", HidNpadButton_A);
        if (!(g.Tall && CurrentPage == Page::Settings))
            add("X", "Settings", HidNpadButton_X);
        add("+", "Exit", HidNpadButton_Plus);
    }
    else if (CurrentPage == Page::Settings)
    {
        add("A", "Open", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        add("+", "Exit", HidNpadButton_Plus);
    }
    else if (AtAchievements())
    {
        add("B", "Back", HidNpadButton_B);
        add("X", "Game settings", HidNpadButton_X);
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
        if (rom && HaveAccount)
            add("Y", "Achievements", HidNpadButton_Y);
        add("\xE2\x88\x92", Cfg.Get(SettingId::FileNames) ? "Titles" : "File names", HidNpadButton_Minus);
        add("+", "Exit", HidNpadButton_Plus);
    }
    else if (CurrentPage == Page::Wireless)
    {
        Wireless.Hints(add);
        add("+", "Exit", HidNpadButton_Plus);
    }
    else
    {
        // The release notes.
        if (Notes.Failed())
            add("A", "Try again", HidNpadButton_A);
        else if (CanInstall())
            add("A", "Install", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        add("+", "Exit", HidNpadButton_Plus);
    }

    // In portrait the pages are below the list: that sideways leads to them
    // from any row, at the left.
    const bool toPages = g.Tall && !Prompt.Open && update.Now == Updater::Step::None && FocusOn == Focus::Content &&
                         HasContent() && (CurrentPage != Page::Wireless || Wireless.InList());
    if (toPages)
        Hints.insert(Hints.begin(), {kSideways, T("Menu"), HidNpadButton_Left, 0, 0, 0, 0});

    // Laid out from the right. In portrait the long names of some languages
    // leave less than the usual space between them, or too little: X is then
    // left out, which is also on the panel's button and the Settings page,
    // and after it the minus button, which only changes the names.
    auto chipW = [&](const Hint& h) { return std::max(26.f, Font.Measure(h.Key, 14, FontWeight::Medium) + 14); };
    float gap = 24;
    if (g.Tall && Hints.size() > 1)
    {
        auto room = [&]()
        {
            float all = 0;
            for (const Hint& h : Hints)
                all += chipW(h) + 8 + Font.Measure(h.Label, 16);
            return (g.W - 2 * 28 - all) / (Hints.size() - 1);
        };
        for (const u64 button : {(u64)HidNpadButton_X, (u64)HidNpadButton_Minus})
        {
            if (toPages && room() < 12)
                Hints.erase(std::remove_if(Hints.begin(), Hints.end(),
                                           [&](const Hint& h) { return h.Button == button; }), Hints.end());
        }
        gap = std::min(gap, room());
    }
    float right = g.W - 28;
    for (auto it = Hints.rbegin(); it != Hints.rend(); ++it)
    {
        const float chip = chipW(*it);
        const float w = chip + 8 + Font.Measure(it->Label, 16);
        const float x = toPages && it->Key == kSideways ? 28 : right - w;
        const float y = g.Footer.Y + 15;
        ui.Rect(x, y, chip, 26, c.Chip, 13);
        const float kw = Font.Measure(it->Key, 14, FontWeight::Medium);
        Font.Draw(ui, x + (chip - kw) / 2, y + 3, it->Key, 14, c.ChipInk, FontWeight::Medium);
        Font.Draw(ui, x + chip + 8, y + 2, it->Label, 16, c.Ink);
        const float reach = std::min(8.f, gap / 2); // around it, for touch
        it->X = x - reach;
        it->Y = g.Footer.Y;
        it->W = w + 2 * reach;
        it->H = g.Footer.H;
        right = x - gap;
    }

    if (!g.Tall)
        DrawWhere(ui, std::max(0.f, right - 28 - 16));
}

void Library::DrawWhere(UiRender& ui, float w)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    std::string text;
    u32 color = c.Dim;
    if (!Message.empty())
    {
        text = Message;
        color = c.Warn;
    }
    else if (CurrentPage == Page::Games || CurrentPage == Page::Favorites)
    {
        // What the search found is in this folder or below it; the favorites
        // are anywhere.
        std::string dir = CurrentPage == Page::Games ? Dir : "";
        if (const std::vector<Item>& items = Items(ListIndex());
            (Searching() || CurrentPage == Page::Favorites) && !items.empty())
            dir = FolderOfROM(items[Selected[ListIndex()]].Path);
        if (!dir.empty() && dir.back() == ':')
            dir += '/'; // the card's root
        text = dir;
        // In portrait a long path loses its start, not the folder itself.
        for (size_t slash = 0; g.Tall && Font.Measure(text.c_str(), 16) > w;)
        {
            slash = dir.find('/', slash + 1);
            if (slash == std::string::npos || slash + 1 >= dir.size())
                break;
            text = "\xE2\x80\xA6" + dir.substr(slash);
        }
    }
    else if (CurrentPage == Page::Recent)
        text = T("Recently played games");
    else if (CurrentPage == Page::Settings)
        text = T("Settings for every game");
    else if (CurrentPage == Page::Firmware)
        text = T("The console's own menu, without a game");
    else if (CurrentPage == Page::Wireless)
        text = Wireless.Status();
    Font.Draw(ui, 28, g.WhereY, text.c_str(), 16, color, FontWeight::Regular, w);
}

}

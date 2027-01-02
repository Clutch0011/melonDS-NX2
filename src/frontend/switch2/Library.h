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

#ifndef SWITCH2_LIBRARY_H
#define SWITCH2_LIBRARY_H

#include <array>
#include <memory>
#include <string>
#include <vector>

#include <switch/types.h>

#include "AchievementList.h"
#include "Emulator.h"
#include "Favorites.h"
#include "PlayTime.h"
#include "Question.h"
#include "ReleaseNotes.h"
#include "Resume.h"
#include "RomFinder.h"
#include "RomInfo.h"
#include "TitleText.h"
#include "TouchScroll.h"
#include "UiRender.h"
#include "Updater.h"
#include "WirelessUi.h"

namespace Switch2
{

class Config;
class UiFont;

// The screen outside a game: a sidebar (Recent, Favorites, Games, Boot
// firmware, Wireless, Settings, About), the list of the current page and a
// panel with the selected game's details. Controller and touch. The settings
// screen itself is SettingsScreen, the Wireless page WirelessUi. With the Switch held in portrait the details are
// below the list, and the pages side by side below them; its Settings page is
// then the settings' category list itself. About leads to the release notes,
// which take its place; a newer version of the app is marked there and can be
// installed from them. Y at a game shows its achievements in place of the list
// and the details. The folder's games are in the order of the names they are
// shown with; ZR looks for games in it and in the folders below it, and the
// list then has what was found, until B. ZL marks a game with a star: those
// are together on the Favorites page. The plus button exits, after a
// question.
class Library
{
public:
    enum class Action
    {
        None,
        Launch,    // SelectedPath() was chosen: AskResume or start it
        Resume,    // AskResume's answers, for the same ROM
        StartOver,
        OpenSettings,
        OpenSettingsCategory,
        OpenGameSettings,
        AskSearch,
        BootFirmware,
        Quit,
        Restart,
    };

    Library(RomInfoCache& roms, UiFont& font, Config& config, ReleaseFeed& releases, Updater& updater,
            const std::string& startDir);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // The way the Switch is held (View::Turn): portrait has a shape of its
    // own. A touch that began before the turn does nothing more.
    void SetTurn(int turn);

    // One frame of input: the buttons pressed this frame and held, and the
    // touch in logical pixels (UiRender), all as the player sees them (View,
    // TurnDirections).
    Action Update(u64 down, u64 held, bool touching, float touchX, float touchY);
    void Render(UiRender& ui);

    // The ROM to start after Update returned Launch, Resume or StartOver.
    const std::string& SelectedPath() const { return Launched; }
    // The game whose settings to open after OpenGameSettings: its
    // Config::GameKey and its title.
    const std::string& SettingsGame() const { return SettingsKey; }
    const std::string& SettingsTitle() const { return SettingsName; }
    const std::string& CurrentDir() const { return Dir; }

    // The category list on the Settings page (portrait): whether the cursor
    // is in it, its category (the one to open after OpenSettingsCategory),
    // going there, and going back to where the player was before.
    // Not while the question to exit is open: the cursor is in that.
    bool AtSettings() const { return CurrentPage == Page::Settings && FocusOn == Focus::Content && !Prompt.Open; }
    int SettingsCategory() const { return CategoryIndex; }
    void ShowSettings(int category);
    void LeaveSettings();

    // After AskSearch: what to start typing from (the search on the screen,
    // or ""), and what was typed.
    const std::string& SearchText() const { return Query; }
    void Search(const std::string& text);

    // A line shown in the footer, such as a load error.
    void SetMessage(const std::string& message) { Message = message; }
    // Asks whether to go on where this game was closed; Update then returns
    // Resume or StartOver, or nothing when the player goes back. With the box
    // ticked not to be asked again, the answer is the setting from then on.
    void AskResume(const std::string& path, const Resume::Place& place);
    // After such an answer: a message with the setting and where it is; "" else.
    const std::string& AnswerKept() const { return KeptNote; }
    // A window over the library, until OK.
    void ShowNotice(const std::string& title, const std::string& text);
    // A message over the list for some seconds, with a second line.
    void ShowToast(const std::string& text, const std::string& below = "");
    // Asks GitHub for a newer version of the app, unless Settings says not
    // to, and tells about one with a message. Once, when the app starts.
    void CheckForUpdates();
    void SetJITAvailable(bool available) { JITAvailable = available; }
    // The BIOS files, for the firmware page (read again when it opens).
    void SetBios(const BiosStatus& bios) { Bios = bios; }
    // The shared font check (UiFont::SharedFontSummary), for About.
    void SetSystemFonts(const std::string& summary) { SystemFonts = summary; }
    // The game whose achievements are on the screen, for Achievements::LookAt:
    // its ROM. Empty without one, and when its settings have none.
    std::string AchievementsOf() const { return AchBlock().empty() ? AchRom : std::string(); }
    void SetAchievements(Achievements::List list);
    void SetPictures(AchievementList::Pictures from) { AchList.SetPictures(std::move(from)); }
    // An account is logged in: the footer then names the button for them,
    // which works without one too and tells how to log in.
    void SetHaveAccount(bool have) { HaveAccount = have; }
    // For the details of a game; they stay with the caller.
    void SetPlayTimes(const PlayTimes& times) { Played = &times; }
    // A game started: it goes to the top of Recent.
    void NoteLaunched(const std::string& path);
    // A game ended: the selected ROM's save details are read again.
    void RefreshSave() { SelectedFile.clear(); }
    // A ROM's title as the list shows it, and its details when known (for
    // the in-game menu).
    std::string GameTitle(const std::string& path, RomInfo* info);

private:
    enum class Page { Recent, Favorites, Games, Firmware, Wireless, Settings, About, Count };
    enum class Focus { Sidebar, Content };

    struct Item
    {
        std::string Name; // file or folder name (in a zip: the name there)
        std::string Path;
        bool IsDir = false;
        // A .zip: with one DS ROM it is that game (Member is its path), with
        // more it opens like a folder. ZipRoms: -2 not read yet, -1 not a
        // zip that can be read.
        bool IsZip = false;
        int ZipRoms = -2;
        std::string Member;
        u64 PlayedAt = 0;  // Recent: seconds since 1970 UTC
        bool HaveInfo = false;
        u32 InfoGen = ~0u;
        RomInfo Info;
        UiTexture Icon;
        // The name it is shown with, for the order. A ROM's title may still
        // have to be read: until then its file name.
        std::u32string Key;
        bool KeyKnown = false;
    };

    // A ROM or zip that the search goes through.
    struct Candidate
    {
        std::string Path;
        std::vector<std::u32string> Texts; // TitleText::Letters
        std::u32string Code;
        bool Known = false;  // its details are read: Texts has all of them
        bool NoGame = false; // an empty zip, or one with more ROMs (they are candidates themselves)
        bool Shown = false;
    };

    struct RecentEntry
    {
        u64 PlayedAt;
        std::string Path;
    };

    struct Hint
    {
        const char* Key;
        const char* Label;
        u64 Button;
        float X, Y, W, H; // set when drawn, for taps
    };

    struct Box
    {
        float X = 0, Y = 0, W = 0, H = 0;
        bool Contains(float x, float y) const { return W > 0 && x >= X && x < X + W && y >= Y && y < Y + H; }
    };

    // Where everything is, in logical pixels of the screen as it is held
    // now: for drawing and for touch.
    struct Shape
    {
        bool Tall = false; // portrait
        float W = 0, H = 0;
        float HeaderH = 0; // portrait: the name and the clock, at the top
        Box Nav;           // the pages: a sidebar, in portrait a bar above the footer
        float TitleY = 0;  // the page's title, at the left of Rows
        Box Rows;          // the list scrolls in it
        Box Panel;         // the details: beside the list, in portrait below it
        float ButtonsY = 0; // Start and Settings in it
        Box Footer;
        float WhereY = 0; // the folder or a message: in the footer, in portrait on top of Panel
    };
    Shape Layout() const;

    // The cursor can go into the page: a list, wireless play, the release
    // notes, in portrait the settings' categories too.
    bool HasContent() const
    {
        return IsListPage() || CurrentPage == Page::Wireless || CurrentPage == Page::About ||
               (CurrentPage == Page::Settings && Layout().Tall);
    }
    void EnterContent();
    // On About with the cursor in the page.
    bool AtNotes() const { return CurrentPage == Page::About && FocusOn == Focus::Content; }
    ReleaseNotes::Area NotesArea() const;
    // The selected game's achievements, over the page's list and panel; the
    // cursor is in them while they are open.
    bool AtAchievements() const { return !AchRom.empty(); }
    void OpenAchievements();
    void CloseAchievements();
    // Why this game's settings show none; "" when they do.
    std::string AchBlock() const;
    bool AchUsable() const { return AchList.Usable() && AchBlock().empty(); }
    Box AchArea() const;
    void FitAchievements(float scale = 0);
    // Sets NewVersion from the latest release as it is known now.
    void LookForNewVersion();
    // On the release notes, with one to install.
    bool CanInstall() { return AtNotes() && NewVersion && !Notes.Asking() && !Notes.Failed(); }
    void AskInstall();
    // While the update runs, and when it has ended.
    Action UpdateInstall(const Updater::View& update, u64 down);
    bool AtLastRow() const;
    // The answer to AskResume from now on, for the game if it has the setting
    // of its own, or for all.
    void KeepAnswer(bool resume);
    // Recent, Games and Favorites (0, 1, 2) each keep their own list and
    // position.
    static constexpr int kLists = 3;
    bool IsListPage() const
    {
        return CurrentPage == Page::Recent || CurrentPage == Page::Favorites || CurrentPage == Page::Games;
    }
    int ListIndex() const { return CurrentPage == Page::Recent ? 0 : CurrentPage == Page::Favorites ? 2 : 1; }
    // One frame of input, without the menu sound (Update adds it).
    Action UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY);
    // Where the cursor is and what a button changes, to hear when the cursor
    // moves or a button does something (UiSound).
    std::array<int, 15> MenuState() const;
    std::vector<Item>& Items(int list) { return list == 0 ? RecentItems : list == 1 ? GameItems : FavoriteItems; }
    const std::vector<Item>& Items(int list) const { return const_cast<Library*>(this)->Items(list); }
    std::vector<Item>& ListItems() { return Items(ListIndex()); }

    // Lists a folder; false (and a message) if it cannot be opened, and
    // then the list stays as it was. Takes a copy: the path is often an
    // item's, which the new list replaces (that left Dir reading freed
    // memory, and B could then lead nowhere).
    bool OpenDir(std::string dir);
    // Lists the DS ROMs in a zip as a folder (Dir is then the zip's path).
    bool OpenZip(const std::string& zip);
    // The new list of the Games page, for the folder or zip dir.
    void SetGameItems(std::vector<Item> items, const std::string& dir);
    // Selects the item of this path on the Games page, if it is there.
    bool SelectPath(const std::string& path);
    // Item::Key for those of a list that need it. False while a title is
    // unknown.
    bool MakeKeys(int list);
    // Puts Games or Favorites in order; the cursor stays on its item, or with
    // stayOnTop on the first row if it is there.
    void SortItems(int list, bool stayOnTop);
    // Again when the titles have been read, or the names shown are others.
    void KeepInOrder();
    bool Searching() const { return !Query.empty(); }
    bool StillSearching() const { return Finder.Busy() || UnknownCandidates > 0; }
    void StepSearch();
    void Learn(size_t candidate);
    void LeaveSearch();
    // A at a zip: starts its one ROM, opens it, or says why not.
    void ActivateZip(const Item& item, Action& action);
    // A game to start (a ROM, or a zip with one), and the ROM's path.
    static bool IsGame(const Item& item) { return !item.IsDir && (!item.IsZip || item.ZipRoms == 1); }
    static const std::string& RomPathOf(const Item& item) { return item.IsZip ? item.Member : item.Path; }
    void LoadRecent();
    void SaveRecent();
    void BuildRecentItems();
    // The list of the Favorites page, again when it is not as Marked has it.
    void BuildFavoriteItems();
    // Marks the selected game, or takes that back. On the Favorites page it
    // stays in the list until the player goes to another page.
    void ToggleFavorite();
    bool IsFavorite(const Item& item) const { return IsGame(item) && Marked.Has(RomPathOf(item)); }
    void ClearItems(std::vector<Item>& items);
    void SetSidebar(int index);
    void Select(int index);
    void KeepSelectionVisible() { KeepSelectionVisible(ListIndex()); }
    void KeepSelectionVisible(int list);
    float MaxScroll(int list) const;
    void Activate(Action& action);
    // The sidebar's A on a page that does something (Settings, Boot
    // firmware) rather than open a list.
    void ActivatePage(Action& action);
    void OpenAllSettings(Action& action);
    void OpenGameSettings(Action& action);
    bool CanBootFirmware() const;
    void AskExit();
    void Back();
    void HandleTouch(bool touching, float x, float y, Action& action);
    void Tap(float x, float y, Action& action);
    void RefreshInfo(Item& item);
    void UpdateSelectedFile();
    void UpdateStatus();
    std::string DisplayTitle(const Item& item, std::string* rest = nullptr) const;
    // The title in the banner alone, whatever the list shows; "" without one.
    std::string BannerTitle(const RomInfo& info, std::string* rest = nullptr) const;

    void DrawSidebar(UiRender& ui);
    void DrawTabs(UiRender& ui); // the sidebar in portrait
    // A page's mark, 20x20; back: the color behind it.
    void DrawPageMark(UiRender& ui, Page page, float x, float y, u32 ink, u32 back);
    // The clock and the battery, from x on, or with their right end there.
    void DrawStatus(UiRender& ui, float x, float y, bool toLeft);
    void DrawList(UiRender& ui);
    void DrawDetail(UiRender& ui);
    void DrawAchievements(UiRender& ui);
    // Beside a list: how far it is, when it is longer than its space.
    void DrawScrollBar(UiRender& ui, float x, float y, float view, float scroll, float content);
    // The panel of a page without a list: a title and a text.
    void DrawNote(UiRender& ui, const char* title, const char* text);
    void DrawSettings(UiRender& ui);
    void DrawCategories(UiRender& ui); // DrawSettings in portrait
    void DrawFirmware(UiRender& ui);
    void DrawAbout(UiRender& ui);
    void DrawInstall(UiRender& ui, const Updater::View& update);
    void DrawToast(UiRender& ui);
    void DrawFooter(UiRender& ui);
    // A message, or else the folder or what the page is.
    void DrawWhere(UiRender& ui, float w);
    void DrawIcon(UiRender& ui, const Item& item, float x, float y, float size);
    void DrawButton(UiRender& ui, Box& box, float x, float y, const char* key, const char* label, u32 fill, u32 ink);
    // ZL and a star, with their right end there.
    void DrawFavoriteButton(UiRender& ui, float right, float y, bool on);

    RomInfoCache& Roms;
    UiFont& Font;
    Config& Cfg;

    Page CurrentPage = Page::Games;
    int SidebarIndex = (int)Page::Games;
    Focus FocusOn = Focus::Content;

    std::string Dir;
    std::vector<Item> GameItems; // of Dir, or what the search has found
    std::vector<Item> RecentItems;
    std::vector<RecentEntry> Recent;
    std::vector<Item> FavoriteItems;
    Favorites Marked;
    bool FavoritesOld = true; // FavoriteItems is not as Marked has it
    const PlayTimes* Played = nullptr;
    int Selected[kLists] = {};
    float Scroll[kLists] = {};
    float ScrollTarget[kLists] = {};

    struct Order
    {
        bool KeysMissing = false; // MakeKeys
        u32 KeysGen = 0;          // the details it knew (RomInfoCache::Generation)
        int NamesShown = -1;      // file names or titles, and their language
    };
    Order Orders[kLists]; // Recent's is not used

    std::string Query; // Searching
    TitleText::Words QueryWords;
    std::u32string QueryLetters;
    std::string BeforeSearch; // the selected item's path
    RomFinder Finder;
    std::vector<Candidate> Candidates;
    size_t UnknownCandidates = 0;
    u32 SearchGen = 0;
    bool FoundNew = false; // since the list was made
    u64 FoundMS = 0;       // when it was made

    ReleaseFeed& Feed;
    Updater& Installer;
    ReleaseNotes Notes;
    // The version that can be installed over this one; null without one.
    // Latest when it is newer than this app, else null.
    const Release* NewVersion = nullptr;
    std::shared_ptr<const Release> Latest;
    bool TellNew = false;        // when GitHub has answered (CheckForUpdates)
    bool InstalledShown = false; // the picture that stays while the app starts again

    std::string ToastText, ToastBelow;
    u64 ToastStartMS = 0; // 0: not drawn yet

    // The plus button's (and ShowNotice's), AskInstall's or AskResume's.
    enum class PromptKind { Exit, Install, Resume };
    Question Prompt;
    PromptKind PromptIs = PromptKind::Exit;
    std::string KeptNote; // AnswerKept
    UiTexture PlacePicture; // AskResume's
    int CategoryIndex = 0; // AtSettings
    // Where ShowSettings was called from, until the player picks a page.
    bool HaveBackPage = false;
    Page BackPage = Page::Games;
    Focus BackFocus = Focus::Content;

    // The selected game's save file.
    std::string SelectedFile;
    bool SelectedHasSave = false;
    u64 SelectedSaveSize = 0, SelectedSaveTime = 0;

    std::string AchRom, AchKey, AchTitle; // AtAchievements: the ROM, its Config::GameKey, its title
    AchievementList AchList;
    bool HaveAccount = false;

    WirelessUi Wireless; // Page::Wireless

    std::string Message;
    std::string Launched;
    std::string SettingsKey, SettingsName;
    std::string SystemFonts;
    bool JITAvailable = false;
    BiosStatus Bios;

    int Turn = 0; // SetTurn
    // Held directions repeat after a delay.
    int RepeatFrames = 0;
    u64 PendingDown = 0; // buttons of a tapped hint, for the next frame
    TouchScroll Touch;

    std::vector<Hint> Hints;
    Box StartButton, SettingsButton, PageButton, SearchButton, FavoriteButton, InstallButton, CancelButton, ToastBox;
    Box PageBoxes[(int)Page::Count]; // in the sidebar, or the bar
    std::vector<Box> CategoryBoxes;

    std::string Clock;
    u32 Battery = 0;
    bool HaveBattery = false;
    bool Charging = false;
    u64 LastStatusMS = 0;
    bool PsmReady = false;
};

}

#endif

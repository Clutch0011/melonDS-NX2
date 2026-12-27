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

#include "GameMenu.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>

#include <switch.h>

#include "ARCodeFile.h"
#include "GbaAuto.h"
#include "Lang.h"
#include "RomInfo.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"
#include "UiSound.h"
#include "Util.h"

using melonDS::ARCode;
using melonDS::ARCodeCat;
using melonDS::ARCodeItem;

namespace Switch2
{

namespace
{

// Sizes, in logical pixels; where things are: GameMenu::Layout.
constexpr float kPanelW = 340;
constexpr float kEntryTop = 116;
constexpr float kEntryStep = 54;
constexpr float kEntryH = 46;
constexpr float kMargin = 24; // around the page's card
constexpr float kPageTop = 92; // from the card's top to its rows
// The display page leaves the middle free, where the screens usually are.
constexpr float kDisplayW = 400;
constexpr float kRowH = 56, kRowStep = 62;
constexpr float kDisplayRowH = 48, kDisplayStep = 51; // its rows, lower and closer together: they are many
constexpr float kThumbH = 146, kGridRowStep = 210, kUndoH = 48;
constexpr float kCheatRowH = 52, kCheatRowStep = 58, kCheatHeaderH = 40;
// An achievement: the mark, then the title and the description, then its
// points; the row's height goes with the text.
constexpr float kAchHeaderH = 40, kAchGap = 6, kAchPad = 10, kAchMark = 26, kAchTextX = 54;
constexpr float kAchTitle = 17, kAchText = 14;

constexpr int kRepeatDelay = 15;
constexpr int kRepeatRate = 5;
constexpr u64 kMessageMS = 4000;

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight;
constexpr u64 kPageUp = HidNpadButton_L; // the achievements
constexpr u64 kPageDown = HidNpadButton_R;

const char* kChevronLeft = "\xE2\x80\xB9";  // U+2039
const char* kChevronRight = "\xE2\x80\xBA"; // U+203A

const SettingId kDisplayRows[] = {SettingId::AutoRotate, SettingId::SwitchPosition, SettingId::ScreenLayout,
                                  SettingId::ScreenSizing, SettingId::ScreenSwap, SettingId::GameRotation,
                                  SettingId::RotateButtons, SettingId::Overlay};
constexpr int kDisplayCount = sizeof(kDisplayRows) / sizeof(kDisplayRows[0]);

u32 WithAlpha(u32 color, u32 alpha)
{
    return (alpha << 24) | (color & 0xFFFFFF);
}

const char* EntryName(int entry, bool lidClosed)
{
    static const char* kNames[] = {"Continue", "Save states", "Cheats", "Achievements", "Close lid", "Reset",
                                   "Display", "GBA slot", "Settings", "Close game"};
    if (entry == 4 && lidClosed)
        return T("Open lid");
    return T(kNames[entry]);
}

}

GameMenu::~GameMenu()
{
    Close();
}

void GameMenu::Open(const GameInfo& info)
{
    Close();
    Game = info;
    if (info.Animation)
        Icon = UiRender::CreateTexture(32, 32 * info.Animation->Pictures, info.Animation->Pixels.data(), true);
    else if (info.Icon)
        Icon = UiRender::CreateTexture(32, 32, info.Icon, true);
    Game.Icon = nullptr; // the caller's; the texture has it now
    Selected = Entry::Continue;
    FocusOn = Focus::Entries;
    SlotSel = 0;
    CheatSel = 0;
    DisplaySel = 0;
    GbaSel = 0;
    Gba = GbaView();
    GbaAtEntry.clear();
    CheatScroll = CheatScrollTarget = 0;
    SetAchievements({});
    Prompt = Dialog();
    Busy.clear();
    Message.clear();
    MessageUntilMS = 0;
    RepeatFrames = 0;
    PendingDown = 0;
    Touch.Reset();
    BuildCheatRows();
}

void GameMenu::Close()
{
    UiRender::DeleteTexture(Icon);
    for (SlotView& s : Slots)
    {
        UiRender::DeleteTexture(s.Picture);
        s = SlotView();
    }
    CheatRows.clear();
    AchRows.clear();
    Ach = {};
}

void GameMenu::SetSlot(int slot, const SaveStates::SlotInfo& info)
{
    if (slot < 1 || slot > SaveStates::kSlots)
        return;
    SlotView& s = Slots[slot - 1];
    UiRender::DeleteTexture(s.Picture);
    s.Exists = info.Exists;
    s.SavedAt = info.SavedAt;
    if (info.Exists && !info.Picture.empty())
        s.Picture = UiRender::CreateTexture(SaveStates::kThumbWidth, SaveStates::kThumbHeight, info.Picture.data(), false);
}

void GameMenu::SetMessage(const std::string& text, bool warn)
{
    Message = text;
    MessageWarn = warn;
    MessageUntilMS = TimeMS() + kMessageMS;
}

int GameMenu::SavedCount() const
{
    int n = 0;
    for (const SlotView& s : Slots)
        n += s.Exists ? 1 : 0;
    return n;
}

bool GameMenu::CheatsOn() const
{
    return Cfg.Get(SettingId::Cheats, Game.GameKey) != 0;
}

int GameMenu::DisplayValue(SettingId id) const
{
    return Game.GameKey.empty() ? Cfg.Get(id) : Cfg.Get(id, Game.GameKey);
}

void GameMenu::SetTurn(int turn)
{
    if (turn == Turn)
        return;
    Turn = turn;
    Touch.Interrupt();
    // The list of codes has another height now, and that of the
    // achievements another width.
    KeepCheatVisible();
    CheatScroll = CheatScrollTarget;
    BuildAchRows();
    AchScroll = AchScrollTarget;
}

GameMenu::Shape GameMenu::Layout(Entry page) const
{
    Shape s;
    s.Tall = Portrait();
    s.W = s.Tall ? UiRender::kHeight : UiRender::kWidth;
    s.H = s.Tall ? UiRender::kWidth : UiRender::kHeight;

    // Portrait: the footer's message has a line of its own above the hints.
    const float footerH = s.Tall ? 92 : 56;
    s.Footer = {0, s.H - footerH, s.W, footerH};
    s.HintY = s.Footer.Y + (s.Tall ? 50 : 15);
    s.MessageY = s.Footer.Y + (s.Tall ? 14 : 17);

    const float entriesH = kEntryTop + (int)Entry::Count * kEntryStep;
    if (s.Tall)
        s.Panel = {0, s.Footer.Y - entriesH, s.W, entriesH};
    else
        s.Panel = {0, 0, kPanelW, s.Footer.Y};
    s.EntryTop = s.Panel.Y + kEntryTop;

    // Below the codes, about the selected one: more lines in portrait.
    const float cheatAboutH = s.Tall ? 128 : 84;
    if (s.Tall)
    {
        // At the bottom, as high as the page needs, so that the game shows
        // above it.
        float h = 0;
        switch (page)
        {
        case Entry::SaveStates: h = kPageTop + 3 * kGridRowStep + 8; break;
        case Entry::Cheats: h = std::clamp(kPageTop + CheatContentHeight() + 8 + cheatAboutH, 400.f, 1000.f); break;
        case Entry::Achievements: h = std::clamp(kPageTop + AchContentHeight() + 16, 200.f, 1000.f); break;
        case Entry::Display: h = kPageTop + kDisplayCount * kDisplayStep + 120; break;
        case Entry::GbaSlot: h = 620; break;
        default: break;
        }
        s.Card = {kMargin, s.Footer.Y - kMargin - h, s.W - 2 * kMargin, h};
    }
    else if (page == Entry::Display)
        s.Card = {s.W - kMargin - kDisplayW, kMargin, kDisplayW, kPageTop + kDisplayCount * kDisplayStep + 116};
    else
        s.Card = {kPanelW + kMargin, kMargin, s.W - kPanelW - 2 * kMargin, s.Footer.Y - 2 * kMargin};

    s.GridX = s.Card.X + 28;
    s.GridY = s.Card.Y + kPageTop;
    s.Columns = s.Tall ? 3 : 4;
    s.CellW = s.Tall ? 193 : 194;
    const float gridW = s.Card.W - 56;
    s.CellStepX = s.CellW + (gridW - s.Columns * s.CellW) / (s.Columns - 1);
    if (s.Tall)
        s.Undo = {s.GridX + 2 * s.CellStepX, s.GridY + 2 * kGridRowStep, s.CellW, kThumbH};
    else
        s.Undo = {s.GridX, s.GridY + 2 * kGridRowStep + 4, gridW, kUndoH};

    s.ListTop = s.Card.Y + kPageTop;
    s.ListBottom = s.Card.Y + s.Card.H - (page == Entry::Achievements ? 16 : cheatAboutH);
    return s;
}

bool GameMenu::PageFocusable(Entry entry) const
{
    switch (entry)
    {
    case Entry::SaveStates: return Game.HasROM;
    case Entry::Cheats: return Game.HasROM;
    case Entry::Achievements: return AchUsable();
    case Entry::Display: return true;
    case Entry::GbaSlot: return GbaUsable();
    default: return false;
    }
}

// ---------------------------------------------------------------- GBA slot

void GameMenu::SetGba(const GbaView& view)
{
    Gba = view;
    GbaSel = std::clamp(GbaSel, 0, GbaRowCount() - 1);
}

int GameMenu::GbaChoice() const
{
    return DisplayValue(SettingId::GbaSlot);
}

GameMenu::GbaRow GameMenu::GbaRowAt(int row) const
{
    if (row == 0)
        return GbaRow::Cart;
    int next = 1;
    if (GbaChoice() == kGbaGame && row == next++)
        return GbaRow::Rom;
    if (Gba.Solar >= 0 && row == next)
        return GbaRow::Sun;
    return GbaRow::None;
}

int GameMenu::GbaRowCount() const
{
    return 1 + (GbaChoice() == kGbaGame ? 1 : 0) + (Gba.Solar >= 0 ? 1 : 0);
}

GameMenu::Action GameMenu::ChangeGba(int row, int direction, bool wrap)
{
    switch (GbaRowAt(row))
    {
    case GbaRow::Cart:
    {
        const SettingDef& d = Setting(SettingId::GbaSlot);
        const int n = (int)d.Values.size(), v = GbaChoice();
        int nv = v + direction;
        nv = wrap ? (nv % n + n) % n : std::clamp(nv, 0, n - 1);
        if (nv == v)
            return Action::None;
        Cfg.SetGame(SettingId::GbaSlot, Game.GameKey, nv);
        return Action::GbaChanged;
    }
    case GbaRow::Rom:
        return Action::PickGbaRom;
    case GbaRow::Sun:
    {
        int nv = Gba.Solar + direction;
        nv = wrap ? (nv % 11 + 11) % 11 : std::clamp(nv, 0, 10);
        if (nv == Gba.Solar)
            return Action::None;
        Gba.Solar = nv;
        return Action::SolarChanged;
    }
    default:
        return Action::None;
    }
}

GameMenu::Action GameMenu::LeaveGba()
{
    FocusOn = Focus::Entries;
    if (Gba.Inserted == GbaAtEntry)
        return Action::None;
    GbaAtEntry = Gba.Inserted;
    // Asked as Reset is (Settings > Interface); never reset unasked.
    if (!Cfg.Get(SettingId::ConfirmActions))
    {
        SetMessage(T("Most games see a new GBA cartridge only after a reset"));
        return Action::None;
    }
    Ask(T("Reset the game?"), T("Most games look at the GBA slot only when they start: reset so that the game sees "
        "the new cartridge. What you did since you last saved is lost."), T("Reset"), Action::Reset, 0);
    Prompt.Cancel = T("Later");
    return Action::None;
}

// ---------------------------------------------------------------- cheats

void GameMenu::SetCheats(melonDS::ARCodeFile* cheats)
{
    Game.Cheats = cheats;
    BuildCheatRows();
    SelectCheat(CheatSel);
}

int GameMenu::CheatCount() const
{
    int n = 0;
    for (const CheatRow& r : CheatRows)
        n += r.Type == CheatRow::Code ? 1 : 0;
    return n;
}

// The cheats switch, the import from usrcheat.dat, then the codes of the
// .mch file (none when the game has no file yet).
void GameMenu::BuildCheatRows()
{
    CheatRows.clear();
    if (!Game.HasROM)
        return;

    float y = 0;
    auto add = [&](CheatRow row, float h, float step) {
        row.Y = y;
        row.H = h;
        y += step;
        CheatRows.push_back(row);
    };

    CheatRow master;
    master.Type = CheatRow::Master;
    master.Name = "Cheats for this game";
    add(master, kCheatRowH, kCheatRowStep);

    CheatRow importRow;
    importRow.Type = CheatRow::Import;
    importRow.Name = "Import from usrcheat.dat";
    add(importRow, kCheatRowH, kCheatRowStep);

    if (!Game.Cheats)
        return;

    auto addCode = [&](ARCode& code, ARCodeCat* cat) {
        CheatRow row;
        row.Type = CheatRow::Code;
        row.Name = code.Name.empty() ? T("(no name)") : code.Name;
        row.CodePtr = &code;
        row.Cat = cat;
        add(row, kCheatRowH, kCheatRowStep);
    };

    for (ARCodeItem& item : Game.Cheats->RootCat.Children)
    {
        if (std::holds_alternative<ARCodeCat>(item))
        {
            ARCodeCat& cat = std::get<ARCodeCat>(item);
            CheatRow header;
            header.Type = CheatRow::Header;
            header.Name = cat.Name.empty() ? T("(no name)") : cat.Name;
            header.Cat = &cat;
            y += 6;
            add(header, kCheatHeaderH, kCheatHeaderH);
            for (ARCodeItem& child : cat.Children)
                if (std::holds_alternative<ARCode>(child))
                    addCode(std::get<ARCode>(child), &cat);
        }
        else
        {
            addCode(std::get<ARCode>(item), nullptr);
        }
    }
}

float GameMenu::CheatViewHeight() const
{
    const Shape s = Layout(Entry::Cheats);
    return s.ListBottom - s.ListTop;
}

float GameMenu::CheatContentHeight() const
{
    return CheatRows.empty() ? 0 : CheatRows.back().Y + CheatRows.back().H;
}

float GameMenu::CheatMaxScroll() const
{
    return std::max(0.f, CheatContentHeight() - CheatViewHeight());
}

void GameMenu::SelectCheat(int row)
{
    if (CheatRows.empty())
        return;
    row = std::clamp(row, 0, (int)CheatRows.size() - 1);
    CheatSel = row;
    KeepCheatVisible();
}

void GameMenu::KeepCheatVisible()
{
    if (CheatRows.empty())
        return;
    const float view = CheatViewHeight();
    float top = CheatRows[CheatSel].Y;
    // Show the category header above its first code.
    if (CheatSel > 0 && CheatRows[CheatSel - 1].Type == CheatRow::Header)
        top = CheatRows[CheatSel - 1].Y;
    KeepVisible(top, CheatRows[CheatSel].Y + CheatRows[CheatSel].H, CheatScrollTarget, view, CheatMaxScroll());
}

void GameMenu::KeepVisible(float top, float bottom, float& target, float view, float max)
{
    Touch.Stop();
    if (top < target)
        target = top;
    if (bottom > target + view)
        target = bottom - view;
    target = std::clamp(target, 0.f, max);
}

GameMenu::Action GameMenu::ToggleCheat(int row)
{
    if (row < 0 || row >= (int)CheatRows.size())
        return Action::None;
    CheatRow& r = CheatRows[row];
    if (r.Type == CheatRow::Master)
    {
        const int v = CheatsOn() ? 0 : 1;
        if (Game.GameKey.empty())
            Cfg.Set(SettingId::Cheats, v);
        else
            Cfg.SetGame(SettingId::Cheats, Game.GameKey, v);
        return Action::SettingsChanged;
    }
    if (r.Type == CheatRow::Import)
    {
        // The import replaces the file's codes: ask first when it has some.
        const int n = CheatCount();
        if (n == 0)
            return Action::ImportCheats;
        Ask(T("Replace the codes?"),
            TF("The %d codes in %s are replaced with this game's codes from usrcheat.dat.", n, Game.CheatName.c_str()),
            T("Import"), Action::ImportCheats, 0);
        return Action::None;
    }
    if (r.Type != CheatRow::Code || !r.CodePtr)
        return Action::None;

    const bool on = !r.CodePtr->Enabled;
    // A category may allow one code at a time (as the Qt cheat manager).
    if (on && r.Cat && r.Cat->OnlyOneCodeEnabled)
        for (ARCodeItem& child : r.Cat->Children)
            if (std::holds_alternative<ARCode>(child))
                std::get<ARCode>(child).Enabled = false;
    r.CodePtr->Enabled = on;
    return Action::CheatsChanged;
}

// ---------------------------------------------------------- achievements

void GameMenu::SetAchievements(Achievements::List list)
{
    AchRows.clear(); // they point into the old list
    Ach = std::move(list);
    AchSel = 0;
    AchScroll = AchScrollTarget = 0;
    BuildAchRows();
    SelectAch(0);
    if (Selected == Entry::Achievements && !AchUsable())
        FocusOn = Focus::Entries;
}

std::string GameMenu::AchNote() const
{
    using State = Achievements::GameState;
    switch (Ach.State)
    {
    case State::LoggedOut:
        return T("Achievements need an account at RetroAchievements: log in under Settings > RetroAchievements in the "
                 "main menu.");
    case State::Off:
        if (Cfg.Overrides(SettingId::Achievements, Game.GameKey))
            return T("Achievements are off for this game. Switch them on in this menu under Settings > RetroAchievements.");
        return T("Achievements are off. Switch them on under Settings > RetroAchievements in the main menu.");
    case State::Loading:
        return T("Loading this game's achievements\xE2\x80\xA6");
    case State::Waiting:
        return T("No connection to RetroAchievements; trying again");
    case State::Ready:
        return TF("%s has no achievements yet", Ach.Game.c_str());
    default:
        if (!Game.HasROM)
            return T("Achievements need a game.");
        if (!Gba.Available)
            return T("There are no achievements in DSi mode.");
        return T("RetroAchievements does not know this ROM. It knows a game by what is in its file, so that a "
                 "patched ROM or another version of the game may be unknown.");
    }
}

void GameMenu::BuildAchRows()
{
    AchRows.clear();
    if (!AchUsable())
        return;
    const float rowW = Layout(Entry::Achievements).Card.W - 32;
    float y = 0;
    for (const Achievements::Section& section : Ach.Sections)
    {
        AchRow header;
        header.Header = &section;
        header.Y = AchRows.empty() ? 0 : y + 6;
        header.H = kAchHeaderH;
        y = header.Y + header.H;
        AchRows.push_back(std::move(header));
        for (const Achievements::Item& item : section.Items)
        {
            AchRow row;
            row.Item = &item;
            row.Points = Achievements::PointsText(item.Points);
            row.Side = item.Unlocked ? FormatWhen(item.UnlockedAt) : item.Progress;
            const float side = std::max(Font.Measure(row.Points.c_str(), kAchText),
                                        Font.Measure(row.Side.c_str(), kAchText, FontWeight::Medium));
            row.TextW = rowW - kAchTextX - 20 - side - 16;
            float h = Font.WrappedHeight(row.TextW, item.Title.c_str(), kAchTitle, FontWeight::Medium);
            if (!item.Description.empty())
                h += 2 + Font.WrappedHeight(row.TextW, item.Description.c_str(), kAchText);
            row.Y = y;
            row.H = 2 * kAchPad + h;
            y += row.H + kAchGap;
            AchRows.push_back(std::move(row));
        }
    }
    KeepAchVisible();
}

float GameMenu::AchViewHeight() const
{
    const Shape s = Layout(Entry::Achievements);
    return s.ListBottom - s.ListTop;
}

float GameMenu::AchMaxScroll() const
{
    return std::max(0.f, AchContentHeight() - AchViewHeight());
}

// The row, or the one below a heading.
void GameMenu::SelectAch(int row)
{
    if (AchRows.empty())
        return;
    row = std::clamp(row, 0, (int)AchRows.size() - 1);
    AchSel = AchRows[row].Header ? row + 1 : row; // a heading has at least one
    KeepAchVisible();
}

void GameMenu::KeepAchVisible()
{
    if (AchSel < 0 || AchSel >= (int)AchRows.size())
        return;
    // With the heading above its first one.
    const bool first = AchSel > 0 && AchRows[AchSel - 1].Header;
    KeepVisible(AchRows[first ? AchSel - 1 : AchSel].Y, AchRows[AchSel].Y + AchRows[AchSel].H, AchScrollTarget,
                AchViewHeight(), AchMaxScroll());
}

// ---------------------------------------------------------------- display

bool GameMenu::DisplayLocked(SettingId id) const
{
    switch (id)
    {
    case SettingId::SwitchPosition:
        return DisplayValue(SettingId::AutoRotate);
    case SettingId::ScreenLayout:
        // As SetupLayout (Display.cpp).
        return ((Turn ^ QuarterTurns(DisplayValue(SettingId::GameRotation))) & 1) != 0;
    default:
        return false;
    }
}

std::string GameMenu::DisplayLabel(SettingId id) const
{
    if (!DisplayLocked(id))
        return Setting(id).Label(DisplayValue(id));
    return id == SettingId::ScreenLayout ? Setting(id).Label(kLayoutStacked) : std::string(T("Auto"));
}

bool GameMenu::ChangeDisplay(int row, int direction, bool wrap)
{
    if (row < 0 || row >= kDisplayCount)
        return false;
    const SettingId id = kDisplayRows[row];
    if (DisplayLocked(id))
    {
        SetMessage(id != SettingId::ScreenLayout ? T("Turn Auto-rotate off first.")
                   : Turn & 1                    ? T("In portrait the screens are always stacked.")
                                                 : T("With Game rotation on, the layout is fixed in landscape."), true);
        return false;
    }
    const SettingDef& d = Setting(id);
    const int v = DisplayValue(id);
    int nv = v;
    if (d.Type == SettingType::Toggle)
        nv = v ? 0 : 1;
    else
    {
        const int n = (int)d.Values.size();
        nv = v + direction;
        nv = wrap ? (nv % n + n) % n : std::clamp(nv, 0, n - 1);
    }
    if (nv == v)
        return false;
    auto set = [&](SettingId s, int value) {
        if (Game.GameKey.empty())
            Cfg.Set(s, value);
        else
            Cfg.SetGame(s, Game.GameKey, value);
    };
    set(id, nv);
    // Auto-rotate off: the picture stays the way it is turned now, not
    // that of a position chosen some other time.
    if (id == SettingId::AutoRotate && !nv && DisplayValue(SettingId::SwitchPosition) != ChoiceOfTurns(Turn))
        set(SettingId::SwitchPosition, ChoiceOfTurns(Turn));
    return true;
}

// ---------------------------------------------------------------- input

void GameMenu::Ask(const std::string& title, const std::string& text, const std::string& confirm, Action action, int slot)
{
    Prompt = Dialog();
    Prompt.Open = true;
    Prompt.Title = title;
    Prompt.Text = text;
    Prompt.Confirm = confirm;
    Prompt.OnConfirm = action;
    Prompt.SlotNum = slot;
    Prompt.Choice = 0;
}

GameMenu::Action GameMenu::Activate(Entry entry)
{
    switch (entry)
    {
    case Entry::Continue:
        return Action::Continue;
    case Entry::SaveStates:
        if (!Game.HasROM)
            SetMessage(T("Save states need a game: the firmware has none."), true);
        else
            FocusOn = Focus::Page;
        return Action::None;
    case Entry::Cheats:
        if (!Game.HasROM)
            SetMessage(T("Cheats need a game."), true);
        else
            FocusOn = Focus::Page;
        return Action::None;
    case Entry::Achievements:
        if (AchUsable()) // otherwise the note beside or above the list tells why
            FocusOn = Focus::Page;
        return Action::None;
    case Entry::Lid:
        return Action::ToggleLid;
    case Entry::Reset:
        // Settings > Interface > Ask before reset or close.
        if (!Cfg.Get(SettingId::ConfirmActions))
            return Action::Reset;
        Ask(T("Reset the game?"), T("It starts again from the beginning. What you did since you last saved is lost."),
            T("Reset"), Action::Reset, 0);
        return Action::None;
    case Entry::Display:
        FocusOn = Focus::Page;
        return Action::None;
    case Entry::GbaSlot:
        if (!GbaUsable())
            SetMessage(Gba.Available ? T("The GBA slot is set for each game; in the DS menu it is empty.")
                                     : T("The DSi has no GBA slot."), true);
        else
        {
            FocusOn = Focus::Page;
            GbaAtEntry = Gba.Inserted;
        }
        return Action::None;
    case Entry::Settings:
        return Action::OpenSettings;
    case Entry::CloseGame:
        if (!Cfg.Get(SettingId::ConfirmActions))
            return Action::CloseGame;
        Ask(T("Close the game?"), T("Back to the list. The game's save file stays; what you did since you last saved "
            "is lost."), T("Close game"), Action::CloseGame, 0);
        return Action::None;
    default:
        return Action::None;
    }
}

GameMenu::Action GameMenu::Update(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    // A click when a direction moves the cursor or changes a value on the
    // Display page, or another button does something (an action, or a change
    // on screen); a tapped hint counts as its button. Not for other taps.
    const u64 pressed = down | PendingDown;
    const std::array<int, 9> before = MenuState();
    const Action action = UpdateInput(down, held, touching, touchX, touchY);
    const u64 moves = kUp | kDown | kLeft | kRight | kPageUp | kPageDown;
    const u64 buttons = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y | HidNpadButton_Plus |
                        HidNpadButton_Minus;
    const bool changed = MenuState() != before;
    const bool valueChanged = action == Action::SettingsChanged || action == Action::GbaChanged ||
                              action == Action::SolarChanged;
    if (pressed & buttons ? action != Action::None || changed
                          : ((pressed | held) & moves) && (changed || valueChanged))
        UiSound::Click();
    return action;
}

std::array<int, 9> GameMenu::MenuState() const
{
    return {(int)Prompt.Open, Prompt.Choice, (int)FocusOn, (int)Selected, SlotSel, CheatSel, AchSel, DisplaySel, GbaSel};
}

GameMenu::Action GameMenu::UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    if (!Busy.empty())
    {
        PendingDown = 0;
        if (touching)
            Touch.IgnoreTouch();
        else
            Touch.Reset();
        return Action::None;
    }

    Action action = Action::None;
    down |= PendingDown;
    PendingDown = 0;

    HandleTouch(touching, touchX, touchY, action);
    if (down)
        Touch.Stop();
    if (action != Action::None)
        return action;

    // Directions fire on press, then repeat while held.
    const u64 dirMask = kUp | kDown | kLeft | kRight | kPageUp | kPageDown;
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

    if (Prompt.Open)
        return UpdateDialog(down, nav);

    if (FocusOn == Focus::Page)
    {
        switch (Selected)
        {
        case Entry::SaveStates: return UpdateStates(down, nav);
        case Entry::Cheats: return UpdateCheats(down, nav);
        case Entry::Achievements: return UpdateAchievements(down, nav);
        case Entry::Display: return UpdateDisplay(down, nav);
        case Entry::GbaSlot: return UpdateGba(down, nav);
        default: FocusOn = Focus::Entries; break;
        }
    }

    const int count = (int)Entry::Count;
    if (nav & kUp)
        Selected = (Entry)(((int)Selected + count - 1) % count);
    else if (nav & kDown)
        Selected = (Entry)(((int)Selected + 1) % count);

    if (down & HidNpadButton_A)
        return Activate(Selected);
    if ((down & kRight) && PageFocusable(Selected))
    {
        FocusOn = Focus::Page;
        if (Selected == Entry::GbaSlot)
            GbaAtEntry = Gba.Inserted;
    }
    else if (down & HidNpadButton_B)
        return Action::Continue;
    return Action::None;
}

GameMenu::Action GameMenu::UpdateStates(u64 down, u64 nav)
{
    if (down & HidNpadButton_B)
    {
        FocusOn = Focus::Entries;
        return Action::None;
    }

    const bool tall = Portrait();
    const int columns = Layout().Columns;
    if (SlotSel == kUndoCell)
    {
        // In portrait it is the grid's last cell.
        if (nav & kUp)
            SlotSel = tall ? kUndoCell - columns : SaveStates::kSlots - 1;
        else if (nav & kLeft)
        {
            if (tall)
                SlotSel = kUndoCell - 1;
            else
                FocusOn = Focus::Entries;
        }
        else if ((down & HidNpadButton_A) && CanUndo)
            return Action::UndoLoad;
        return Action::None;
    }

    const int col = SlotSel % columns, row = SlotSel / columns;
    if (nav & kLeft)
    {
        // Back to the list on the left; in portrait only B closes the page.
        if (col > 0)
            SlotSel--;
        else if (!tall)
            FocusOn = Focus::Entries;
    }
    else if ((nav & kRight) && col < columns - 1)
        SlotSel++;
    else if ((nav & kUp) && row > 0)
        SlotSel -= columns;
    else if (nav & kDown)
        SlotSel = std::min(SlotSel + columns, tall && row == 2 ? SlotSel : kUndoCell);
    if (SlotSel == kUndoCell)
        return Action::None;

    // A loads, Y saves (2026-11-27; the other way round before).
    const int slot = SlotSel + 1;
    const SlotView& s = Slots[SlotSel];
    if (down & HidNpadButton_A)
    {
        if (!s.Exists)
        {
            SetMessage(TF("Slot %d is empty: Y saves in it", slot), true);
            return Action::None;
        }
        ActionSlot = slot;
        return Action::LoadSlot;
    }
    else if (down & HidNpadButton_Y)
    {
        ActionSlot = slot;
        if (!s.Exists)
            return Action::SaveSlot;
        const std::string when = FormatWhen(s.SavedAt);
        Ask(TF("Save over slot %d?", slot),
            when.empty() ? std::string(T("The state saved there is replaced."))
                         : TF("The state saved %s is replaced.", when.c_str()),
            T("Save"), Action::SaveSlot, slot);
    }
    else if ((down & HidNpadButton_X) && s.Exists)
    {
        Ask(TF("Delete slot %d?", slot), T("The state file and its picture are deleted."), T("Delete"),
            Action::DeleteSlot, slot);
    }
    return Action::None;
}

GameMenu::Action GameMenu::UpdateCheats(u64 down, u64 nav)
{
    if (down & (HidNpadButton_B | (Portrait() ? 0 : kLeft)))
    {
        FocusOn = Focus::Entries;
        return Action::None;
    }
    if (nav & (kUp | kDown))
    {
        const int step = (nav & kUp) ? -1 : 1;
        int row = CheatSel + step;
        while (row >= 0 && row < (int)CheatRows.size() && CheatRows[row].Type == CheatRow::Header)
            row += step;
        if (row >= 0 && row < (int)CheatRows.size())
            SelectCheat(row);
    }
    if (down & HidNpadButton_A)
        return ToggleCheat(CheatSel);
    return Action::None;
}

GameMenu::Action GameMenu::UpdateAchievements(u64 down, u64 nav)
{
    if (down & (HidNpadButton_B | (Portrait() ? 0 : kLeft)))
    {
        FocusOn = Focus::Entries;
        return Action::None;
    }
    const int rows = (int)AchRows.size();
    if (nav & kUp)
    {
        // The top of the list shows its heading.
        if (AchSel > 1)
            SelectAch(AchRows[AchSel - 1].Header ? AchSel - 2 : AchSel - 1);
    }
    else if (nav & kDown)
        SelectAch(AchSel + 1);
    else if (nav & (kPageUp | kPageDown))
    {
        // As far as the list shows, and at least one row.
        const int step = (nav & kPageUp) ? -1 : 1;
        const float from = AchRows[AchSel].Y, view = AchViewHeight();
        int row = AchSel + step;
        while (row + step >= 0 && row + step < rows && fabsf(AchRows[row + step].Y - from) < view - AchRows[row + step].H)
            row += step;
        SelectAch(row);
    }
    return Action::None;
}

GameMenu::Action GameMenu::UpdateDisplay(u64 down, u64 nav)
{
    if (down & HidNpadButton_B)
    {
        FocusOn = Focus::Entries;
        return Action::None;
    }
    if (nav & kUp)
        DisplaySel = std::max(0, DisplaySel - 1);
    else if (nav & kDown)
        DisplaySel = std::min(kDisplayCount - 1, DisplaySel + 1);

    bool changed = false;
    if (nav & kLeft)
        changed = ChangeDisplay(DisplaySel, -1, false);
    else if (nav & kRight)
        changed = ChangeDisplay(DisplaySel, 1, false);
    else if (down & HidNpadButton_A)
        changed = ChangeDisplay(DisplaySel, 1, true);
    else if ((down & HidNpadButton_Y) && !Game.GameKey.empty() && !DisplayLocked(kDisplayRows[DisplaySel]) &&
             Cfg.Overrides(kDisplayRows[DisplaySel], Game.GameKey))
    {
        Cfg.ClearGame(kDisplayRows[DisplaySel], Game.GameKey);
        changed = true;
    }
    return changed ? Action::SettingsChanged : Action::None;
}

GameMenu::Action GameMenu::UpdateGba(u64 down, u64 nav)
{
    if (down & HidNpadButton_B)
        return LeaveGba();
    const int rows = GbaRowCount();
    if (nav & kUp)
        GbaSel = std::max(0, GbaSel - 1);
    else if (nav & kDown)
        GbaSel = std::min(rows - 1, GbaSel + 1);
    GbaSel = std::clamp(GbaSel, 0, rows - 1);

    const GbaRow row = GbaRowAt(GbaSel);
    if (nav & kLeft)
    {
        if (row == GbaRow::Rom)
            return Portrait() ? Action::None : LeaveGba();
        return ChangeGba(GbaSel, -1, false);
    }
    if (nav & kRight)
        return row == GbaRow::Rom ? Action::None : ChangeGba(GbaSel, 1, false);
    if (down & HidNpadButton_A)
        return ChangeGba(GbaSel, 1, true);
    if ((down & HidNpadButton_Y) && row == GbaRow::Cart && Cfg.Overrides(SettingId::GbaSlot, Game.GameKey))
    {
        Cfg.ClearGame(SettingId::GbaSlot, Game.GameKey);
        return Action::GbaChanged;
    }
    return Action::None;
}

GameMenu::Action GameMenu::UpdateDialog(u64 down, u64 nav)
{
    if (Prompt.Update(down, nav) != Question::Answer::Yes)
        return Action::None;
    ActionSlot = Prompt.SlotNum;
    return Prompt.OnConfirm;
}

void GameMenu::HandleTouch(bool touching, float x, float y, Action& action)
{
    // The lists of codes and of achievements scroll by dragging.
    const bool ach = Selected == Entry::Achievements;
    TouchScroll::Area list = {};
    if ((ach ? AchUsable() : Selected == Entry::Cheats) && PageShown() && !Prompt.Open)
    {
        const Shape s = Layout();
        list = {s.Card.X, s.ListTop, s.Card.W, s.ListBottom - s.ListTop};
    }
    if (Touch.Update(touching, x, y, list, ach ? &AchScroll : &CheatScroll, ach ? &AchScrollTarget : &CheatScrollTarget,
                     ach ? AchMaxScroll() : CheatMaxScroll()))
        Tap(Touch.StartX, Touch.StartY, action);
}

void GameMenu::Tap(float x, float y, Action& action)
{
    for (const Hint& h : Hints)
    {
        if (x >= h.X && x < h.X + h.W && y >= h.Y && y < h.Y + h.H)
        {
            PendingDown |= h.Button;
            return;
        }
    }

    if (Prompt.Open)
    {
        if (Prompt.Tap(x, y))
            PendingDown |= HidNpadButton_A;
        return;
    }

    const Shape s = Layout();
    if (ListShown() && s.Panel.Has(x, y))
    {
        const int index = (int)floorf((y - s.EntryTop) / kEntryStep);
        if (index >= 0 && index < (int)Entry::Count && y - s.EntryTop - index * kEntryStep < kEntryH)
        {
            // Leaving the GBA page after a change asks about a reset first.
            if (Selected == Entry::GbaSlot && FocusOn == Focus::Page && Gba.Inserted != GbaAtEntry)
            {
                action = LeaveGba();
                return;
            }
            Selected = (Entry)index;
            FocusOn = Focus::Entries;
            action = Activate(Selected);
        }
        return;
    }

    if (!PageShown() || !s.Card.Has(x, y))
        return;
    switch (Selected)
    {
    case Entry::SaveStates:
    {
        if (!Game.HasROM)
            return;
        for (int i = 0; i < SaveStates::kSlots; i++)
        {
            const float cx = s.GridX + (i % s.Columns) * s.CellStepX;
            const float cy = s.GridY + (i / s.Columns) * kGridRowStep;
            if (x >= cx && x < cx + s.CellW && y >= cy && y < cy + kThumbH + 50)
            {
                SlotSel = i;
                FocusOn = Focus::Page;
                return;
            }
        }
        if (s.Undo.Has(x, y))
        {
            SlotSel = kUndoCell;
            FocusOn = Focus::Page;
            if (CanUndo)
                action = Action::UndoLoad;
        }
        return;
    }
    case Entry::Cheats:
    {
        if (!Game.HasROM || y < s.ListTop || y >= s.ListBottom)
            return;
        const float offset = y - s.ListTop + CheatScroll;
        for (int i = 0; i < (int)CheatRows.size(); i++)
        {
            const CheatRow& r = CheatRows[i];
            if (r.Type != CheatRow::Header && offset >= r.Y && offset < r.Y + r.H)
            {
                FocusOn = Focus::Page;
                SelectCheat(i);
                action = ToggleCheat(i);
                return;
            }
        }
        return;
    }
    case Entry::Achievements:
    {
        if (y < s.ListTop || y >= s.ListBottom)
            return;
        const float offset = y - s.ListTop + AchScroll;
        for (int i = 0; i < (int)AchRows.size(); i++)
        {
            if (AchRows[i].Item && offset >= AchRows[i].Y && offset < AchRows[i].Y + AchRows[i].H)
            {
                FocusOn = Focus::Page;
                SelectAch(i);
                return;
            }
        }
        return;
    }
    case Entry::Display:
    {
        const float top = s.Card.Y + kPageTop;
        if (y < top)
            return;
        const int index = (int)floorf((y - top) / kDisplayStep);
        if (index < 0 || index >= kDisplayCount || y - top - index * kDisplayStep >= kDisplayRowH)
            return;
        if (FocusOn == Focus::Page && index == DisplaySel)
        {
            if (ChangeDisplay(index, 1, true))
                action = Action::SettingsChanged;
        }
        else
        {
            FocusOn = Focus::Page;
            DisplaySel = index;
        }
        return;
    }
    case Entry::GbaSlot:
    {
        const float top = s.Card.Y + kPageTop;
        if (!GbaUsable() || y < top)
            return;
        const int index = (int)floorf((y - top) / kRowStep);
        if (index < 0 || index >= GbaRowCount() || y - top - index * kRowStep >= kRowH)
            return;
        if (FocusOn != Focus::Page)
            GbaAtEntry = Gba.Inserted;
        const bool again = FocusOn == Focus::Page && index == GbaSel;
        FocusOn = Focus::Page;
        GbaSel = index;
        // The ROM row opens the list at once; the others change on a second tap.
        if (again || GbaRowAt(index) == GbaRow::Rom)
            action = ChangeGba(index, 1, true);
        return;
    }
    default:
        return;
    }
}

// ---------------------------------------------------------------- drawing

void GameMenu::Render(UiRender& ui)
{
    Font.SetScale(ui.Scale());
    if (AchScale != ui.Scale())
    {
        // Another number of pixels: the text may break elsewhere.
        AchScale = ui.Scale();
        BuildAchRows();
    }
    if (Selected == Entry::Achievements)
        Touch.Step(AchScroll, AchScrollTarget, AchMaxScroll());
    else
        Touch.Step(CheatScroll, CheatScrollTarget, CheatMaxScroll());
    if (!Message.empty() && TimeMS() >= MessageUntilMS)
        Message.clear();

    // The paused game shows through, dimmer; less so on the display page,
    // whose settings change it.
    ui.Rect(0, 0, ui.Width(), ui.Height(), Selected == Entry::Display ? 0x50000000 : 0xA8000000);

    const bool page = PageShown();
    switch (Selected)
    {
    case Entry::SaveStates:
        if (page)
            DrawStates(ui, FocusOn == Focus::Page);
        break;
    case Entry::Cheats:
        if (page)
            DrawCheats(ui, FocusOn == Focus::Page);
        break;
    case Entry::Achievements:
        if (!AchUsable())
            DrawNote(ui, T("Achievements"), AchNote());
        else if (page)
            DrawAchievements(ui, FocusOn == Focus::Page);
        break;
    case Entry::Display:
        if (page)
            DrawDisplay(ui, FocusOn == Focus::Page);
        break;
    case Entry::GbaSlot:
        if (page)
            DrawGba(ui, FocusOn == Focus::Page);
        break;
    case Entry::Continue:
        DrawNote(ui, T("Continue"), T("Back to the game. B and the Menu hotkey also continue."));
        break;
    case Entry::Lid:
        DrawNote(ui, T(LidClosed ? "Open lid" : "Close lid"),
                 T(LidClosed ? "Sends the game the signal that the lid is open."
                             : "Sends the game the signal that the lid is closed."));
        break;
    case Entry::Reset:
        DrawNote(ui, T("Reset"), T("Starts the game again from the beginning, as turning the DS off and on. What "
                 "you did since you last saved is lost."));
        break;
    case Entry::Settings:
        DrawNote(ui, T("Settings"), T(Game.GameKey.empty()
                 ? "The settings of all games."
                 : "This game's own settings: what you change applies to this game only. The settings every "
                   "game shares are in Settings in the main menu."));
        break;
    case Entry::CloseGame:
        DrawNote(ui, T("Close game"), T("Ends the game and goes back to the list. The game's save file stays; "
                 "what you did since you last saved is lost."));
        break;
    default:
        break;
    }

    if (ListShown())
        DrawEntries(ui);
    DrawFooter(ui);
    if (Prompt.Open)
        Prompt.Render(ui, Font);
    if (!Busy.empty())
        DrawBusy(ui);
}

void GameMenu::DrawEntries(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(g.Panel.X, g.Panel.Y, g.Panel.W, g.Panel.H, WithAlpha(c.Sidebar, 0xF4));

    // The game: icon, title, and that it waits.
    const float iconSize = 64, ix = 20, iy = g.Panel.Y + 22;
    ui.Rect(ix, iy, iconSize, iconSize, c.IconTile, 10);
    if (Icon.Id)
        ui.Picture(Icon, Game.Animation ? Game.Animation->PictureAt(TimeMS()) : 0, ix, iy, iconSize);
    const float tx = ix + iconSize + 16, tw = g.Panel.W - tx - 16;
    Font.Draw(ui, tx, iy + 8, Game.Title.c_str(), 19, c.Ink, FontWeight::Medium, tw);
    Font.Draw(ui, tx, iy + 38, Game.Detail.c_str(), 14, c.Dim, FontWeight::Regular, tw);
    ui.Rect(20, g.Panel.Y + 104, g.Panel.W - 40, 1, c.Line);

    for (int i = 0; i < (int)Entry::Count; i++)
    {
        const float x = 16, w = g.Panel.W - 32, y = g.EntryTop + i * kEntryStep;
        const bool current = i == (int)Selected;
        const bool focused = current && FocusOn == Focus::Entries && !Prompt.Open;
        if (focused)
        {
            ui.Rect(x, y, w, kEntryH, c.Selection, 12);
            ui.Outline(x - 3, y - 3, w + 6, kEntryH + 6, c.Accent, 14, 3);
        }
        else if (current)
        {
            ui.Rect(x, y, w, kEntryH, c.Active, 12);
        }

        // A short value on the right of some entries.
        std::string value;
        switch ((Entry)i)
        {
        case Entry::SaveStates:
            if (Game.HasROM)
            {
                const int n = SavedCount();
                value = n ? TF("%d saved", n) : std::string(T("None yet"));
            }
            break;
        case Entry::Cheats:
            if (Game.HasROM)
                value = T(!Game.Cheats ? "No file" : (CheatsOn() ? "On" : "Off"));
            break;
        case Entry::Achievements:
            if (AchUsable())
                value = std::to_string(Ach.Unlocked) + " / " + std::to_string(Ach.Count);
            else if (Ach.State == Achievements::GameState::Off)
                value = T("Off");
            break;
        case Entry::Display:
            value = DisplayLabel(SettingId::ScreenLayout);
            break;
        case Entry::GbaSlot:
            if (GbaUsable())
                value = Setting(SettingId::GbaSlot).Label(GbaChoice());
            break;
        default:
            break;
        }
        float right = x + w - 18;
        // In portrait the page is not beside the list: the entry opens it.
        if (g.Tall && PageFocusable((Entry)i))
        {
            right -= Font.Measure(kChevronRight, 22, FontWeight::Medium);
            Font.Draw(ui, right, y + 9, kChevronRight, 22, current ? c.Accent : c.Faint, FontWeight::Medium);
            right -= 12;
        }
        if (!value.empty())
        {
            float vw = Font.Measure(value.c_str(), 15), most = 0;
            // Some cartridges have long names: the entry's own name comes first.
            if ((Entry)i == Entry::GbaSlot)
            {
                most = right - 12 - (x + 22) - Font.Measure(EntryName(i, LidClosed), 18, FontWeight::Medium) - 1;
                vw = std::min(vw, most);
            }
            right -= vw;
            Font.Draw(ui, right, y + 14, value.c_str(), 15, c.Dim, FontWeight::Regular, most);
            right -= 12;
        }
        const bool dim = (((Entry)i == Entry::SaveStates || (Entry)i == Entry::Cheats) && !Game.HasROM) ||
                         ((Entry)i == Entry::Achievements && !AchUsable()) ||
                         ((Entry)i == Entry::GbaSlot && !GbaUsable());
        const u32 ink = (Entry)i == Entry::CloseGame ? c.Warn : (dim ? c.Faint : c.Ink);
        Font.Draw(ui, x + 22, y + 12, EntryName(i, LidClosed), 18, current ? c.Accent : ink,
                  current ? FontWeight::Medium : FontWeight::Regular, std::max(40.f, right - x - 22));
    }
}

void GameMenu::DrawNote(UiRender& ui, const char* title, const std::string& text)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    Box note = g.Card;
    note.H = std::max(150.f, 66 + Font.WrappedHeight(note.W - 56, text.c_str(), 16) + 24);
    if (g.Tall)
    {
        // Right above the list.
        note.H = 66 + Font.WrappedHeight(note.W - 56, text.c_str(), 16) + 24;
        note.Y = g.Panel.Y - kMargin - note.H;
    }
    ui.Rect(note.X, note.Y, note.W, note.H, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, note.X + 28, note.Y + 24, title, 22, c.Ink, FontWeight::Medium, note.W - 56);
    Font.DrawWrapped(ui, note.X + 28, note.Y + 66, note.W - 56, text.c_str(), 16, c.Dim);
}

void GameMenu::DrawCard(UiRender& ui, const Shape& g, const char* title)
{
    const Palette& c = Theme::Colors();
    ui.Rect(g.Card.X, g.Card.Y, g.Card.W, g.Card.H, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, g.Card.X + 28, g.Card.Y + 24, title, 22, c.Ink, FontWeight::Medium, g.Card.W - 56);
}

void GameMenu::DrawStates(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    DrawCard(ui, g, T("Save states"));

    if (!Game.HasROM)
    {
        Font.DrawWrapped(ui, g.Card.X + 28, g.Card.Y + 66, g.Card.W - 56,
                         T("Save states are kept next to a game's ROM; the firmware has none."), 16, c.Dim);
        return;
    }

    std::string where = TF("%s to .ml8", Game.StateName.c_str());
    Font.Draw(ui, g.Card.X + 28, g.Card.Y + 56, where.c_str(), 14, c.Dim, FontWeight::Regular, g.Card.W - 56);

    for (int i = 0; i < SaveStates::kSlots; i++)
    {
        const SlotView& s = Slots[i];
        const float x = g.GridX + (i % g.Columns) * g.CellStepX;
        const float y = g.GridY + (i / g.Columns) * kGridRowStep;
        const bool selected = focused && SlotSel == i && !Prompt.Open;

        if (s.Exists && s.Picture.Id)
        {
            ui.Image(s.Picture, x, y, g.CellW, kThumbH);
        }
        else if (s.Exists)
        {
            ui.Rect(x, y, g.CellW, kThumbH, c.IconTile, 8);
            const char* text = T("No picture");
            const float tw = std::min(g.CellW - 12, Font.Measure(text, 14));
            Font.Draw(ui, x + (g.CellW - tw) / 2, y + kThumbH / 2 - 9, text, 14, c.Faint, FontWeight::Regular,
                      g.CellW - 12);
        }
        else
        {
            ui.Outline(x, y, g.CellW, kThumbH, c.Line, 8, 2);
            const char* text = T("Empty");
            const float tw = std::min(g.CellW - 12, Font.Measure(text, 15));
            Font.Draw(ui, x + (g.CellW - tw) / 2, y + kThumbH / 2 - 10, text, 15, c.Faint, FontWeight::Regular,
                      g.CellW - 12);
        }
        if (selected)
            ui.Outline(x - 4, y - 4, g.CellW + 8, kThumbH + 8, c.Accent, 10, 3);

        const std::string label = TF("Slot %d", i + 1);
        Font.Draw(ui, x + 2, y + kThumbH + 8, label.c_str(), 15, selected ? c.Accent : c.Ink, FontWeight::Medium);
        const std::string when = s.Exists ? FormatWhen(s.SavedAt) : "";
        Font.Draw(ui, x + 2, y + kThumbH + 30, s.Exists ? (when.empty() ? T("Saved") : when.c_str()) : "", 14, c.Dim,
                  FontWeight::Regular, g.CellW - 4);
    }

    // Undo load.
    const bool undoSelected = focused && SlotSel == kUndoCell && !Prompt.Open;
    const Box& u = g.Undo;
    ui.Rect(u.X, u.Y, u.W, u.H, undoSelected ? c.Selection : c.Active, 12);
    if (undoSelected)
        ui.Outline(u.X - 3, u.Y - 3, u.W + 6, u.H + 6, c.Accent, 14, 3);
    const char* undo = T(CanUndo ? "Undo load: back to where the game was before the last load"
                                 : "Undo load: nothing loaded yet");
    const u32 undoInk = CanUndo ? c.Ink : c.Faint;
    if (g.Tall)
    {
        const float h = Font.WrappedHeight(u.W - 28, undo, 14);
        Font.DrawWrapped(ui, u.X + 14, u.Y + std::max(8.f, (u.H - h) / 2), u.W - 28, undo, 14, undoInk);
    }
    else
        Font.Draw(ui, u.X + 22, u.Y + 13, undo, 17, undoInk, FontWeight::Regular, u.W - 44);
}

void GameMenu::DrawToggle(UiRender& ui, float right, float y, float h, bool on, bool dim)
{
    const Palette& c = Theme::Colors();
    const float pw = 50, ph = 28, px = right - pw, py = y + (h - ph) / 2;
    const u32 track = on ? (dim ? c.Faint : c.Accent) : c.Line;
    ui.Rect(px, py, pw, ph, track, ph / 2);
    ui.Rect(on ? px + pw - ph + 3 : px + 3, py + 3, ph - 6, ph - 6, on ? c.AccentInk : c.Ground, (ph - 6) / 2);
}

void GameMenu::DrawCheats(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    DrawCard(ui, g, T("Cheats"));

    if (!Game.HasROM)
    {
        Font.DrawWrapped(ui, g.Card.X + 28, g.Card.Y + 66, g.Card.W - 56, T("Cheats belong to a game; the firmware has none."),
                         16, c.Dim);
        return;
    }
    const std::string fileLine = Game.Cheats ? Game.CheatName : TF("%s: no file yet", Game.CheatName.c_str());
    Font.Draw(ui, g.Card.X + 28, g.Card.Y + 56, fileLine.c_str(), 14, c.Dim, FontWeight::Regular, g.Card.W - 56);

    const bool on = CheatsOn();
    const float rowX = g.Card.X + 16, rowW = g.Card.W - 32, right = rowX + rowW - 20;
    ui.PushClip(g.Card.X, g.ListTop - 6, g.Card.W, CheatViewHeight() + 12);
    for (int i = 0; i < (int)CheatRows.size(); i++)
    {
        const CheatRow& r = CheatRows[i];
        const float y = g.ListTop + r.Y - CheatScroll;
        if (y + r.H < g.ListTop - 6)
            continue;
        if (y > g.ListBottom)
            break;
        if (r.Type == CheatRow::Header)
        {
            Font.Draw(ui, rowX + 8, y + 12, r.Name.c_str(), 15, c.Dim, FontWeight::Medium, rowW - 16);
            continue;
        }
        const bool selected = focused && i == CheatSel && !Prompt.Open;
        if (selected)
        {
            ui.Rect(rowX, y, rowW, r.H, c.Selection, 12);
            ui.Outline(rowX - 3, y - 3, rowW + 6, r.H + 6, c.Accent, 15, 3);
        }
        if (r.Type == CheatRow::Import)
        {
            const float cw = Font.Measure(kChevronRight, 22, FontWeight::Medium);
            Font.Draw(ui, right - cw, y + 12, kChevronRight, 22, c.Accent, FontWeight::Medium);
            Font.Draw(ui, rowX + 24, y + 15, T(r.Name.c_str()), 17, c.Accent, FontWeight::Medium, rowW - 24 - 60);
            continue;
        }
        bool value;
        bool dim;
        if (r.Type == CheatRow::Master)
        {
            value = on;
            dim = false;
            if (!Game.GameKey.empty() && Cfg.Overrides(SettingId::Cheats, Game.GameKey))
                ui.Rect(rowX + 9, y + r.H / 2 - 3, 6, 6, c.Accent, 3);
        }
        else
        {
            value = r.CodePtr->Enabled;
            dim = !on;
        }
        DrawToggle(ui, right, y, r.H, value, dim);
        Font.Draw(ui, rowX + 24, y + 15, r.Type == CheatRow::Master ? T(r.Name.c_str()) : r.Name.c_str(),
                  r.Type == CheatRow::Master ? 18 : 17,
                  r.Type == CheatRow::Master ? c.Ink : (dim ? c.Dim : c.Ink),
                  r.Type == CheatRow::Master ? FontWeight::Medium : FontWeight::Regular, rowW - 24 - 90);
    }
    ui.PopClip();

    DrawScrollBar(ui, g, CheatScroll, CheatContentHeight());

    // About the selected row.
    ui.Rect(g.Card.X + 28, g.ListBottom + 10, g.Card.W - 56, 1, c.Line);
    std::string about;
    if (CheatSel >= 0 && CheatSel < (int)CheatRows.size())
    {
        const CheatRow& r = CheatRows[CheatSel];
        if (r.Type == CheatRow::Master)
            about = T(on ? "The codes switched on below run in this game."
                         : "Off: none of the codes run, whatever their switches.");
        else if (r.Type == CheatRow::Import)
            about = TF("Reads this game's codes from usrcheat.dat, the cheat database of flashcarts (in %s, next to "
                       "the ROM or in sdmc:/), into %s in place of its codes. The .mch file of melonDS on PC works "
                       "too.",
                       kDataDir, Game.CheatName.c_str());
        else if (r.CodePtr)
        {
            about = r.CodePtr->Description;
            if (r.Cat && r.Cat->OnlyOneCodeEnabled)
                about += std::string(about.empty() ? "" : "  ") + T("(One code of this category at a time.)");
            if (about.empty())
                about = T("No description.");
            if (!on)
                about = std::string(T("Cheats are off (the first row).")) + " " + about;
        }
    }
    Font.DrawWrapped(ui, g.Card.X + 28, g.ListBottom + 22, g.Card.W - 56, about.c_str(), 15, c.Dim);
}

void GameMenu::DrawScrollBar(UiRender& ui, const Shape& g, float scroll, float content)
{
    const Palette& c = Theme::Colors();
    const float view = g.ListBottom - g.ListTop;
    if (content <= view)
        return;
    const float barH = std::max(40.f, view * view / content);
    const float barY = g.ListTop + (view - barH) * (scroll / (content - view));
    ui.Rect(g.Card.X + g.Card.W - 10, g.ListTop, 4, view, c.Line, 2);
    ui.Rect(g.Card.X + g.Card.W - 10, barY, 4, barH, c.Faint, 2);
}

void GameMenu::DrawAchievements(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    DrawCard(ui, g, T("Achievements"));
    const std::string sum = TF("%u of %u unlocked \xC2\xB7 %u of %u points", Ach.Unlocked, Ach.Count,
                               Ach.PointsUnlocked, Ach.Points);
    Font.Draw(ui, g.Card.X + 28, g.Card.Y + 56, sum.c_str(), 14, c.Dim, FontWeight::Regular, g.Card.W - 56);

    const float rowX = g.Card.X + 16, rowW = g.Card.W - 32, right = rowX + rowW - 20;
    ui.PushClip(g.Card.X, g.ListTop - 6, g.Card.W, g.ListBottom - g.ListTop + 12);
    for (int i = 0; i < (int)AchRows.size(); i++)
    {
        const AchRow& r = AchRows[i];
        const float y = g.ListTop + r.Y - AchScroll;
        if (y + r.H < g.ListTop - 6)
            continue;
        if (y > g.ListBottom + 6)
            break;
        if (r.Header)
        {
            std::string name = T(r.Header->Name);
            if (!r.Header->Set.empty())
                name = r.Header->Set + " \xC2\xB7 " + name;
            name += " (" + std::to_string(r.Header->Items.size()) + ")";
            Font.Draw(ui, rowX + 8, y + 12, name.c_str(), 15, c.Dim, FontWeight::Medium, rowW - 16);
            continue;
        }
        if (focused && i == AchSel && !Prompt.Open)
        {
            ui.Rect(rowX, y, rowW, r.H, c.Selection, 12);
            ui.Outline(rowX - 3, y - 3, rowW + 6, r.H + 6, c.Accent, 15, 3);
        }
        const float mx = rowX + 14, my = y + (r.H - kAchMark) / 2;
        if (r.Item->Unlocked)
        {
            ui.Rect(mx, my, kAchMark, kAchMark, c.Done, kAchMark / 2);
            Font.DrawCentered(ui, mx + kAchMark / 2, my + kAchMark / 2, UiIcons::Tick, 20, c.AccentInk);
        }
        else
            ui.Outline(mx, my, kAchMark, kAchMark, c.Faint, kAchMark / 2, 2);
        const float ty = Font.DrawWrapped(ui, rowX + kAchTextX, y + kAchPad, r.TextW, r.Item->Title.c_str(), kAchTitle,
                                          c.Ink, FontWeight::Medium);
        if (!r.Item->Description.empty())
            Font.DrawWrapped(ui, rowX + kAchTextX, ty + 2, r.TextW, r.Item->Description.c_str(), kAchText, c.Dim);
        Font.Draw(ui, right - Font.Measure(r.Points.c_str(), kAchText), y + kAchPad + 3, r.Points.c_str(), kAchText, c.Dim);
        if (!r.Side.empty())
            Font.Draw(ui, right - Font.Measure(r.Side.c_str(), kAchText, FontWeight::Medium), ty + 2, r.Side.c_str(), kAchText,
                      r.Item->Unlocked ? c.Dim : c.Accent, FontWeight::Medium);
    }
    ui.PopClip();
    DrawScrollBar(ui, g, AchScroll, AchContentHeight());
}

void GameMenu::DrawDisplay(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    DrawCard(ui, g, T("Display"));
    const float x = g.Card.X, w = g.Card.W;
    const bool perGame = !Game.GameKey.empty();
    Font.Draw(ui, x + 28, g.Card.Y + 56, T(perGame ? "For this game" : "For all games"), 14,
              perGame ? c.Accent : c.Dim);

    const float rowX = x + 12, rowW = w - 24, right = rowX + rowW - 16;
    for (int i = 0; i < kDisplayCount; i++)
    {
        const SettingId id = kDisplayRows[i];
        const SettingDef& d = Setting(id);
        const float y = g.Card.Y + kPageTop + i * kDisplayStep;
        const bool locked = DisplayLocked(id);
        const bool selected = focused && i == DisplaySel && !Prompt.Open;
        if (selected)
        {
            ui.Rect(rowX, y, rowW, kDisplayRowH, c.Selection, 12);
            ui.Outline(rowX - 3, y - 3, rowW + 6, kDisplayRowH + 6, c.Accent, 15, 3);
        }
        const bool own = perGame && Cfg.Overrides(id, Game.GameKey);
        if (own)
            ui.Rect(rowX + 8, y + kDisplayRowH / 2 - 3, 6, 6, c.Accent, 3);
        const int v = DisplayValue(id);
        const u32 valueInk = locked ? c.Faint : (perGame && !own) ? c.Dim : c.Accent;

        float valueLeft;
        if (d.Type == SettingType::Toggle)
        {
            DrawToggle(ui, right, y, kDisplayRowH, v != 0, perGame && !own);
            valueLeft = right - 50;
        }
        else
        {
            const std::string value = DisplayLabel(id);
            float vx = right;
            if (selected && !locked)
            {
                vx -= Font.Measure(kChevronRight, 22, FontWeight::Medium);
                Font.Draw(ui, vx, y + 9, kChevronRight, 22, c.Accent, FontWeight::Medium);
                vx -= 10;
            }
            vx -= Font.Measure(value.c_str(), 16, FontWeight::Medium);
            Font.Draw(ui, vx, y + 14, value.c_str(), 16, valueInk, FontWeight::Medium);
            if (selected && !locked)
            {
                vx -= 10 + Font.Measure(kChevronLeft, 22, FontWeight::Medium);
                Font.Draw(ui, vx, y + 9, kChevronLeft, 22, c.Accent, FontWeight::Medium);
            }
            valueLeft = vx;
        }
        Font.Draw(ui, rowX + 20, y + 13, T(d.Name), 17, locked ? c.Faint : c.Ink, FontWeight::Regular,
                  std::max(40.f, valueLeft - rowX - 20 - 10));
    }

    const float ty = g.Card.Y + kPageTop + kDisplayCount * kDisplayStep + 12;
    const char* text = T(perGame
        ? "Seen at once on the game behind. The dots mark this game's own values; Y goes back to the value of "
          "all games. The rest is in Settings."
        : "Seen at once on the game behind. The rest is in Settings.");
    Font.DrawWrapped(ui, x + 28, ty, w - 56, text, 14, c.Dim);
}

void GameMenu::DrawValueRow(UiRender& ui, float x, float y, float w, const char* name, const std::string& value,
                            bool selected, bool chevrons, u32 valueInk)
{
    const Palette& c = Theme::Colors();
    if (selected)
    {
        ui.Rect(x, y, w, kRowH, c.Selection, 12);
        ui.Outline(x - 3, y - 3, w + 6, kRowH + 6, c.Accent, 15, 3);
    }
    float vx = x + w - 16;
    // Selected: chevrons on both sides of a value that changes; a single
    // one for a row that opens something (always shown).
    const bool single = !chevrons;
    if (selected || single)
    {
        vx -= Font.Measure(kChevronRight, 22, FontWeight::Medium);
        Font.Draw(ui, vx, y + 13, kChevronRight, 22, c.Accent, FontWeight::Medium);
        vx -= 10;
    }
    const float nameW = Font.Measure(name, 17);
    // The value gets what the name leaves (a long ROM name is cut).
    const float valueMax = std::max(60.f, vx - (x + 20 + nameW + 24) - (selected && !single ? 32 : 0));
    const float vw = std::min(valueMax, Font.Measure(value.c_str(), 16, FontWeight::Medium));
    vx -= vw;
    Font.Draw(ui, vx, y + 18, value.c_str(), 16, valueInk, FontWeight::Medium, vw);
    if (selected && !single)
    {
        vx -= 10 + Font.Measure(kChevronLeft, 22, FontWeight::Medium);
        Font.Draw(ui, vx, y + 13, kChevronLeft, 22, c.Accent, FontWeight::Medium);
    }
    Font.Draw(ui, x + 20, y + 17, name, 17, c.Ink, FontWeight::Regular, std::max(40.f, vx - x - 20 - 10));
}

void GameMenu::DrawGba(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    DrawCard(ui, g, T("GBA slot"));
    if (!GbaUsable())
    {
        Font.DrawWrapped(ui, g.Card.X + 28, g.Card.Y + 66, g.Card.W - 56,
                         Gba.Available
                             ? T("The GBA slot is set for each game; in the DS menu it is empty.")
                             : T("The DSi has no GBA slot. Set Console to DS in Settings > Emulation to use one."),
                         16, c.Dim);
        return;
    }
    Font.Draw(ui, g.Card.X + 28, g.Card.Y + 56, T("For this game"), 14, c.Accent);

    const float rowX = g.Card.X + 16, rowW = g.Card.W - 32;
    const int choice = GbaChoice();
    const bool own = Cfg.Overrides(SettingId::GbaSlot, Game.GameKey);
    const int rows = GbaRowCount();
    for (int i = 0; i < rows; i++)
    {
        const float y = g.Card.Y + kPageTop + i * kRowStep;
        const bool selected = focused && i == GbaSel && !Prompt.Open;
        switch (GbaRowAt(i))
        {
        case GbaRow::Cart:
            if (own)
                ui.Rect(rowX + 8, y + kRowH / 2 - 3, 6, 6, c.Accent, 3);
            DrawValueRow(ui, rowX, y, rowW, T("Cartridge"), GbaSlotLabel(choice, Game.GameKey), selected, true,
                         own ? c.Accent : c.Dim);
            break;
        case GbaRow::Rom:
        {
            const std::string rom = Cfg.GbaRom(Game.GameKey);
            DrawValueRow(ui, rowX, y, rowW, T("GBA game"), rom.empty() ? T("Choose a ROM") : FileNameOf(rom),
                         selected, false, rom.empty() ? c.Warn : c.Accent);
            break;
        }
        case GbaRow::Sun:
            DrawValueRow(ui, rowX, y, rowW, T("Sunlight"), TF("%d / 10", Gba.Solar), selected, true, c.Accent);
            break;
        default:
            break;
        }
    }

    // What the slot holds now, or why not.
    float ty = g.Card.Y + kPageTop + rows * kRowStep + 10;
    ui.Rect(g.Card.X + 28, ty, g.Card.W - 56, 1, c.Line);
    ty += 16;
    std::string state;
    u32 ink = c.Ink;
    if (!Gba.Error.empty())
    {
        state = Gba.Error;
        ink = c.Warn;
    }
    else if (Gba.Inserted.empty())
        state = T("In the slot: nothing");
    else
        state = TF("In the slot: %s", Gba.Inserted.c_str());
    ty = Font.DrawWrapped(ui, g.Card.X + 28, ty, g.Card.W - 56, state.c_str(), 17, ink) + 12;

    // Auto has its own help, then that of the add-on it puts in.
    int shown = choice;
    if (choice == kGbaAuto)
    {
        ty = Font.DrawWrapped(ui, g.Card.X + 28, ty, g.Card.W - 56,
                              T("Puts in the add-on this game is known to use: the Rumble Pak, the Memory Expansion "
                                "Pak, the Guitar Grip or the Motion Pack. For other games the slot stays empty; a "
                                "solar sensor or a GBA game you choose yourself."),
                              15, c.Dim) + 10;
        shown = AutoGbaAddon(Game.GameKey);
    }
    const char* help = "";
    switch (shown)
    {
    case kGbaNone:
        if (choice == kGbaNone)
            help = "Nothing in the slot, as a DS without a GBA cartridge.";
        break;
    case kGbaGame:
        help = kGbaGameHelp;
        break;
    case kGbaRumble:
        help = "The controller vibrates when the game moves the Rumble Pak's motor. Its strength is in Settings > "
               "Input.";
        break;
    case kGbaExpansion:
        help = "Extra memory that the DS Browser needs.";
        break;
    case kGbaSolar1:
    case kGbaSolar2:
    case kGbaSolar3:
        help = "Boktai's solar sensor, which Lunar Knights (Boktai DS) reads: set the sunlight above, or with the "
               "sunlight hotkeys of Settings > Input. Lunar Knights treats the three Boktai cartridges a little "
               "differently.";
        break;
    case kGbaGuitar:
        help = "The Guitar Grip of Guitar Hero: On Tour. Its four buttons are in Settings > Input (the D-pad unless "
               "you change them); while it is in the slot, they do nothing else.";
        break;
    case kGbaMotion:
        help = "The Motion Pack of Tony Hawk's Motion, which does not start without it. Tilt the Switch, or the "
               "controller you play with, as you would the DS. Auto-rotate waits while you play and works again in "
               "this menu.";
        break;
    case kGbaMotionHomebrew:
        help = "The DS Motion Pak, which some homebrew reads. Tilt the Switch, or the controller you play with, as "
               "you would the DS. Auto-rotate waits while you play and works again in this menu.";
        break;
    default:
        break;
    }
    if (*help)
        ty = Font.DrawWrapped(ui, g.Card.X + 28, ty, g.Card.W - 56, T(help), 15, c.Dim) + 10;
    Font.DrawWrapped(ui, g.Card.X + 28, ty, g.Card.W - 56,
                     T("Most games look at the GBA slot only when they start: reset after a change."), 15, c.Dim);
}

void GameMenu::DrawFooter(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(0, g.Footer.Y, g.Footer.W, g.Footer.H, WithAlpha(c.Sidebar, 0xF4));
    ui.Rect(0, g.Footer.Y, g.Footer.W, 1, c.Line);

    Hints.clear();
    auto add = [&](const char* key, const char* label, u64 button) { Hints.push_back({key, T(label), button, 0, 0, 0, 0}); };
    if (!Busy.empty())
    {
    }
    else if (Prompt.Open)
    {
        add("A", "Choose", HidNpadButton_A);
        add("B", "Cancel", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Page && Selected == Entry::SaveStates)
    {
        if (SlotSel == kUndoCell)
        {
            if (CanUndo)
                add("A", "Undo load", HidNpadButton_A);
        }
        else if (Slots[SlotSel].Exists)
        {
            add("A", "Load", HidNpadButton_A);
            add("Y", "Save", HidNpadButton_Y);
            add("X", "Delete", HidNpadButton_X);
        }
        else
        {
            add("Y", "Save", HidNpadButton_Y);
        }
        add("B", "Back", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Page && Selected == Entry::Cheats)
    {
        const bool onImport = CheatSel >= 0 && CheatSel < (int)CheatRows.size() &&
                              CheatRows[CheatSel].Type == CheatRow::Import;
        add("A", onImport ? "Import" : "Switch", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Page && Selected == Entry::Achievements)
    {
        add("B", "Back", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Page && Selected == Entry::GbaSlot)
    {
        const GbaRow row = GbaRowAt(GbaSel);
        add("A", row == GbaRow::Rom ? "Choose" : "Change", HidNpadButton_A);
        if (row == GbaRow::Cart && Cfg.Overrides(SettingId::GbaSlot, Game.GameKey))
            add("Y", "Use all games", HidNpadButton_Y);
        add("B", "Back", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Page && Selected == Entry::Display)
    {
        add("A", "Change", HidNpadButton_A);
        if (!Game.GameKey.empty() && !DisplayLocked(kDisplayRows[DisplaySel]) &&
            Cfg.Overrides(kDisplayRows[DisplaySel], Game.GameKey))
            add("Y", "Use all games", HidNpadButton_Y);
        add("B", "Back", HidNpadButton_B);
    }
    else
    {
        add("A", Selected == Entry::Continue ? "Continue" : "Choose", HidNpadButton_A);
        add("B", "Continue", HidNpadButton_B);
    }

    float right = g.W - 28;
    for (auto it = Hints.rbegin(); it != Hints.rend(); ++it)
    {
        const float labelW = Font.Measure(it->Label, 16);
        const float w = 26 + 8 + labelW;
        const float x = right - w;
        const float y = g.HintY;
        ui.Rect(x, y, 26, 26, c.Chip, 13);
        const float kw = Font.Measure(it->Key, 14, FontWeight::Medium);
        Font.Draw(ui, x + (26 - kw) / 2, y + 3, it->Key, 14, c.ChipInk, FontWeight::Medium);
        Font.Draw(ui, x + 34, y + 2, it->Label, 16, c.Ink);
        it->X = x - 8;
        it->Y = g.Tall ? y - 12 : g.Footer.Y;
        it->W = w + 16;
        it->H = g.H - it->Y;
        right = x - 24;
    }

    const bool message = !Message.empty();
    if (g.Tall)
        right = g.W;
    Font.Draw(ui, 28, g.MessageY, message ? Message.c_str() : T("Paused: the game waits while the menu is open"), 16,
              message ? (MessageWarn ? c.Warn : c.Accent) : c.Dim, FontWeight::Regular, std::max(0.f, right - 28 - 16));
}

void GameMenu::DrawBusy(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, ui.Width(), ui.Height(), 0x80000000);
    const float w = 460, h = 110, x = (ui.Width() - w) / 2, y = (ui.Height() - h) / 2 - 20;
    ui.Rect(x, y, w, h, c.Panel, 20);
    const float tw = std::min(w - 48, Font.Measure(Busy.c_str(), 20, FontWeight::Medium));
    Font.Draw(ui, x + (w - tw) / 2, y + 28, Busy.c_str(), 20, c.Ink, FontWeight::Medium, w - 48);
    const char* wait = T("One moment");
    const float ww = std::min(w - 48, Font.Measure(wait, 15));
    Font.Draw(ui, x + (w - ww) / 2, y + 64, wait, 15, c.Dim, FontWeight::Regular, w - 48);
}

}

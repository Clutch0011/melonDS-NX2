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
#include "Theme.h"
#include "UiFont.h"
#include "UiSound.h"
#include "Util.h"

using melonDS::ARCode;
using melonDS::ARCodeCat;
using melonDS::ARCodeItem;

namespace Switch2
{

namespace
{

// Layout, in logical pixels of the 1280x720 screen.
constexpr float kPanelW = 340;
constexpr float kFooterY = 664;
constexpr float kFooterH = 56;
constexpr float kEntryTop = 120;
constexpr float kEntryStep = 56;
constexpr float kEntryH = 48;
constexpr float kCardX = 364, kCardY = 24, kCardW = 892, kCardH = 616;
// The display page leaves the middle free, where the screens usually are.
constexpr float kDisplayX = 856, kDisplayW = 400;
constexpr float kRowH = 56, kRowStep = 62;

// The slot grid.
constexpr int kColumns = 4;
constexpr float kGridX = kCardX + 28, kGridY = kCardY + 92;
constexpr float kCellW = 194, kThumbH = 146, kCellGap = 20, kGridRowStep = 210;
constexpr float kUndoY = kGridY + 2 * kGridRowStep + 4, kUndoH = 48;
constexpr float kGridW = kColumns * kCellW + (kColumns - 1) * kCellGap;

// The cheat list.
constexpr float kCheatTop = kCardY + 92;
constexpr float kCheatBottom = kCardY + kCardH - 84;
constexpr float kCheatRowH = 52, kCheatRowStep = 58, kCheatHeaderH = 40;

constexpr int kRepeatDelay = 15;
constexpr int kRepeatRate = 5;
constexpr float kDragThreshold = 12;
constexpr u64 kMessageMS = 4000;

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight;

const char* kChevronLeft = "\xE2\x80\xB9";  // U+2039
const char* kChevronRight = "\xE2\x80\xBA"; // U+203A

const SettingId kDisplayRows[] = {SettingId::ScreenLayout, SettingId::ScreenSizing, SettingId::ScreenRotation,
                                  SettingId::RotateButtons, SettingId::ScreenSwap};
constexpr int kDisplayCount = sizeof(kDisplayRows) / sizeof(kDisplayRows[0]);

u32 WithAlpha(u32 color, u32 alpha)
{
    return (alpha << 24) | (color & 0xFFFFFF);
}

const char* EntryName(int entry, bool lidClosed)
{
    static const char* kNames[] = {"Continue", "Save states", "Cheats", "Close lid", "Reset", "Display",
                                   "GBA slot", "Settings", "Close game"};
    if (entry == 3 && lidClosed)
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
    if (info.Icon)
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
    Prompt = Dialog();
    Busy.clear();
    Message.clear();
    MessageUntilMS = 0;
    RepeatFrames = 0;
    PendingDown = 0;
    TouchWasDown = Dragging = false;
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

bool GameMenu::PageFocusable(Entry entry) const
{
    switch (entry)
    {
    case Entry::SaveStates: return Game.HasROM;
    case Entry::Cheats: return Game.HasROM;
    case Entry::Display: return true;
    case Entry::GbaSlot: return Gba.Available;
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
        if (Game.GameKey.empty())
            Cfg.Set(SettingId::GbaSlot, nv);
        else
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
    return kCheatBottom - kCheatTop;
}

float GameMenu::CheatContentHeight() const
{
    return CheatRows.empty() ? 0 : CheatRows.back().Y + CheatRows.back().H;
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
    const float bottom = CheatRows[CheatSel].Y + CheatRows[CheatSel].H;
    if (top < CheatScrollTarget)
        CheatScrollTarget = top;
    if (bottom > CheatScrollTarget + view)
        CheatScrollTarget = bottom - view;
    CheatScrollTarget = std::clamp(CheatScrollTarget, 0.f, std::max(0.f, CheatContentHeight() - view));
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

// ---------------------------------------------------------------- display

bool GameMenu::ChangeDisplay(int row, int direction, bool wrap)
{
    if (row < 0 || row >= kDisplayCount)
        return false;
    const SettingId id = kDisplayRows[row];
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
    if (Game.GameKey.empty())
        Cfg.Set(id, nv);
    else
        Cfg.SetGame(id, Game.GameKey, nv);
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
        if (!Gba.Available)
            SetMessage(T("The DSi has no GBA slot."), true);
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
    const std::array<int, 8> before = MenuState();
    const Action action = UpdateInput(down, held, touching, touchX, touchY);
    const u64 moves = kUp | kDown | kLeft | kRight;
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

std::array<int, 8> GameMenu::MenuState() const
{
    return {(int)Prompt.Open, Prompt.Choice, (int)FocusOn, (int)Selected, SlotSel, CheatSel, DisplaySel, GbaSel};
}

GameMenu::Action GameMenu::UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    if (!Busy.empty())
    {
        PendingDown = 0;
        TouchWasDown = touching;
        return Action::None;
    }

    Action action = Action::None;
    down |= PendingDown;
    PendingDown = 0;

    HandleTouch(touching, touchX, touchY, action);
    if (action != Action::None)
        return action;

    // Directions fire on press, then repeat while held.
    const u64 dirMask = kUp | kDown | kLeft | kRight;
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

    if (SlotSel == kUndoCell)
    {
        if (nav & kUp)
            SlotSel = kColumns + kColumns - 1;
        else if (nav & kLeft)
            FocusOn = Focus::Entries;
        else if ((down & HidNpadButton_A) && CanUndo)
            return Action::UndoLoad;
        return Action::None;
    }

    const int col = SlotSel % kColumns, row = SlotSel / kColumns;
    if (nav & kLeft)
    {
        if (col == 0)
            FocusOn = Focus::Entries;
        else
            SlotSel--;
    }
    else if ((nav & kRight) && col < kColumns - 1)
        SlotSel++;
    else if ((nav & kUp) && row > 0)
        SlotSel -= kColumns;
    else if (nav & kDown)
    {
        if (row == 0)
            SlotSel += kColumns;
        else
            SlotSel = kUndoCell;
    }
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
    if (down & (HidNpadButton_B | kLeft))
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
    else if ((down & HidNpadButton_Y) && !Game.GameKey.empty() &&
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
        return row == GbaRow::Rom ? LeaveGba() : ChangeGba(GbaSel, -1, false);
    if (nav & kRight)
        return row == GbaRow::Rom ? Action::None : ChangeGba(GbaSel, 1, false);
    if (down & HidNpadButton_A)
        return ChangeGba(GbaSel, 1, true);
    if ((down & HidNpadButton_Y) && row == GbaRow::Cart && !Game.GameKey.empty() &&
        Cfg.Overrides(SettingId::GbaSlot, Game.GameKey))
    {
        Cfg.ClearGame(SettingId::GbaSlot, Game.GameKey);
        return Action::GbaChanged;
    }
    return Action::None;
}

GameMenu::Action GameMenu::UpdateDialog(u64 down, u64 nav)
{
    if (nav & kLeft)
        Prompt.Choice = 0;
    else if (nav & kRight)
        Prompt.Choice = 1;
    if (down & HidNpadButton_B)
    {
        Prompt.Open = false;
        return Action::None;
    }
    if (down & HidNpadButton_A)
    {
        Prompt.Open = false;
        if (Prompt.Choice == 1)
        {
            ActionSlot = Prompt.SlotNum;
            return Prompt.OnConfirm;
        }
    }
    return Action::None;
}

void GameMenu::HandleTouch(bool touching, float x, float y, Action& action)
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
        // The cheat list scrolls by dragging.
        const bool inList = Selected == Entry::Cheats && !Prompt.Open && TouchStartX >= kCardX &&
                            TouchStartX < kCardX + kCardW && TouchStartY >= kCheatTop && TouchStartY < kCheatBottom;
        if (inList)
        {
            if (!Dragging && fabsf(y - TouchStartY) > kDragThreshold)
                Dragging = true;
            if (Dragging)
            {
                const float maxScroll = std::max(0.f, CheatContentHeight() - CheatViewHeight());
                CheatScroll = std::clamp(CheatScroll - (y - TouchLastY), 0.f, maxScroll);
                CheatScrollTarget = CheatScroll;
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
        for (int i = 0; i < 2; i++)
        {
            if (x >= Prompt.ButtonX[i] && x < Prompt.ButtonX[i] + Prompt.ButtonW && y >= Prompt.ButtonY &&
                y < Prompt.ButtonY + Prompt.ButtonH)
            {
                Prompt.Choice = i;
                PendingDown |= HidNpadButton_A;
            }
        }
        return;
    }

    if (x < kPanelW && y < kFooterY)
    {
        const int index = (int)floorf((y - kEntryTop) / kEntryStep);
        if (index >= 0 && index < (int)Entry::Count && y - kEntryTop - index * kEntryStep < kEntryH)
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

    switch (Selected)
    {
    case Entry::SaveStates:
    {
        if (!Game.HasROM)
            return;
        for (int i = 0; i < SaveStates::kSlots; i++)
        {
            const float cx = kGridX + (i % kColumns) * (kCellW + kCellGap);
            const float cy = kGridY + (i / kColumns) * kGridRowStep;
            if (x >= cx && x < cx + kCellW && y >= cy && y < cy + kThumbH + 50)
            {
                SlotSel = i;
                FocusOn = Focus::Page;
                return;
            }
        }
        if (x >= kGridX && x < kGridX + kGridW && y >= kUndoY && y < kUndoY + kUndoH)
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
        if (!Game.HasROM || x < kCardX || x >= kCardX + kCardW || y < kCheatTop || y >= kCheatBottom)
            return;
        const float offset = y - kCheatTop + CheatScroll;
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
    case Entry::Display:
    {
        const float top = kCardY + 92;
        if (x < kDisplayX || x >= kDisplayX + kDisplayW || y < top)
            return;
        const int index = (int)floorf((y - top) / kRowStep);
        if (index < 0 || index >= kDisplayCount || y - top - index * kRowStep >= kRowH)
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
        const float top = kCardY + 92;
        if (!Gba.Available || x < kCardX || x >= kCardX + kCardW || y < top)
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
    const float d = CheatScrollTarget - CheatScroll;
    CheatScroll = fabsf(d) < 0.5f ? CheatScrollTarget : CheatScroll + d * 0.35f;
    if (!Message.empty() && TimeMS() >= MessageUntilMS)
        Message.clear();

    // The paused game shows through, dimmer; less so on the display page,
    // whose settings change it.
    ui.Rect(0, 0, UiRender::kWidth, UiRender::kHeight, Selected == Entry::Display ? 0x50000000 : 0xA8000000);

    switch (Selected)
    {
    case Entry::SaveStates:
        DrawStates(ui, FocusOn == Focus::Page);
        break;
    case Entry::Cheats:
        DrawCheats(ui, FocusOn == Focus::Page);
        break;
    case Entry::Display:
        DrawDisplay(ui, FocusOn == Focus::Page);
        break;
    case Entry::GbaSlot:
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
                 : "This game's own settings: what you change applies to this game only. The buttons and the "
                   "settings every game shares are in Settings in the main menu."));
        break;
    case Entry::CloseGame:
        DrawNote(ui, T("Close game"), T("Ends the game and goes back to the list. The game's save file stays; "
                 "what you did since you last saved is lost."));
        break;
    default:
        break;
    }

    DrawEntries(ui);
    DrawFooter(ui);
    if (Prompt.Open)
        DrawDialog(ui);
    if (!Busy.empty())
        DrawBusy(ui);
}

void GameMenu::DrawEntries(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, kPanelW, kFooterY, WithAlpha(c.Sidebar, 0xF4));

    // The game: icon, title, and that it waits.
    const float iconSize = 64, ix = 20, iy = 22;
    ui.Rect(ix, iy, iconSize, iconSize, c.IconTile, 10);
    if (Icon.Id)
        ui.Image(Icon, ix, iy, iconSize, iconSize);
    const float tx = ix + iconSize + 16, tw = kPanelW - tx - 16;
    Font.Draw(ui, tx, iy + 8, Game.Title.c_str(), 19, c.Ink, FontWeight::Medium, tw);
    Font.Draw(ui, tx, iy + 38, Game.Detail.c_str(), 14, c.Dim, FontWeight::Regular, tw);
    ui.Rect(20, 104, kPanelW - 40, 1, c.Line);

    for (int i = 0; i < (int)Entry::Count; i++)
    {
        const float x = 16, w = kPanelW - 32, y = kEntryTop + i * kEntryStep;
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
        case Entry::Display:
            value = Setting(SettingId::ScreenLayout).Label(DisplayValue(SettingId::ScreenLayout));
            break;
        case Entry::GbaSlot:
            if (Gba.Available)
                value = Setting(SettingId::GbaSlot).Label(GbaChoice());
            break;
        default:
            break;
        }
        float right = x + w - 18;
        if (!value.empty())
        {
            const float vw = Font.Measure(value.c_str(), 15);
            right -= vw;
            Font.Draw(ui, right, y + 14, value.c_str(), 15, c.Dim);
            right -= 12;
        }
        const bool dim = (((Entry)i == Entry::SaveStates || (Entry)i == Entry::Cheats) && !Game.HasROM) ||
                         ((Entry)i == Entry::GbaSlot && !Gba.Available);
        const u32 ink = (Entry)i == Entry::CloseGame ? c.Warn : (dim ? c.Faint : c.Ink);
        Font.Draw(ui, x + 22, y + 12, EntryName(i, LidClosed), 18, current ? c.Accent : ink,
                  current ? FontWeight::Medium : FontWeight::Regular, std::max(40.f, right - x - 22));
    }
}

void GameMenu::DrawNote(UiRender& ui, const char* title, const std::string& text)
{
    const Palette& c = Theme::Colors();
    const float x = kCardX, w = kCardW;
    ui.Rect(x, kCardY, w, 150, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, x + 28, kCardY + 24, title, 22, c.Ink, FontWeight::Medium, w - 56);
    Font.DrawWrapped(ui, x + 28, kCardY + 66, w - 56, text.c_str(), 16, c.Dim);
}

void GameMenu::DrawStates(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    ui.Rect(kCardX, kCardY, kCardW, kCardH, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, kCardX + 28, kCardY + 24, T("Save states"), 22, c.Ink, FontWeight::Medium);

    if (!Game.HasROM)
    {
        Font.DrawWrapped(ui, kCardX + 28, kCardY + 66, kCardW - 56,
                         T("Save states are kept next to a game's ROM; the firmware has none."), 16, c.Dim);
        return;
    }

    std::string where = TF("%s to .ml8", Game.StateName.c_str());
    Font.Draw(ui, kCardX + 28, kCardY + 56, where.c_str(), 14, c.Dim, FontWeight::Regular, kCardW - 56);

    for (int i = 0; i < SaveStates::kSlots; i++)
    {
        const SlotView& s = Slots[i];
        const float x = kGridX + (i % kColumns) * (kCellW + kCellGap);
        const float y = kGridY + (i / kColumns) * kGridRowStep;
        const bool selected = focused && SlotSel == i && !Prompt.Open;

        if (s.Exists && s.Picture.Id)
        {
            ui.Image(s.Picture, x, y, kCellW, kThumbH);
        }
        else if (s.Exists)
        {
            ui.Rect(x, y, kCellW, kThumbH, c.IconTile, 8);
            const char* text = T("No picture");
            const float tw = std::min(kCellW - 12, Font.Measure(text, 14));
            Font.Draw(ui, x + (kCellW - tw) / 2, y + kThumbH / 2 - 9, text, 14, c.Faint, FontWeight::Regular,
                      kCellW - 12);
        }
        else
        {
            ui.Outline(x, y, kCellW, kThumbH, c.Line, 8, 2);
            const char* text = T("Empty");
            const float tw = std::min(kCellW - 12, Font.Measure(text, 15));
            Font.Draw(ui, x + (kCellW - tw) / 2, y + kThumbH / 2 - 10, text, 15, c.Faint, FontWeight::Regular,
                      kCellW - 12);
        }
        if (selected)
            ui.Outline(x - 4, y - 4, kCellW + 8, kThumbH + 8, c.Accent, 10, 3);

        const std::string label = TF("Slot %d", i + 1);
        Font.Draw(ui, x + 2, y + kThumbH + 8, label.c_str(), 15, selected ? c.Accent : c.Ink, FontWeight::Medium);
        const std::string when = s.Exists ? FormatWhen(s.SavedAt) : "";
        Font.Draw(ui, x + 2, y + kThumbH + 30, s.Exists ? (when.empty() ? T("Saved") : when.c_str()) : "", 14, c.Dim,
                  FontWeight::Regular, kCellW - 4);
    }

    // Undo load.
    const bool undoSelected = focused && SlotSel == kUndoCell && !Prompt.Open;
    ui.Rect(kGridX, kUndoY, kGridW, kUndoH, undoSelected ? c.Selection : c.Active, 12);
    if (undoSelected)
        ui.Outline(kGridX - 3, kUndoY - 3, kGridW + 6, kUndoH + 6, c.Accent, 14, 3);
    Font.Draw(ui, kGridX + 22, kUndoY + 13,
              T(CanUndo ? "Undo load: back to where the game was before the last load"
                        : "Undo load: nothing loaded yet"),
              17, CanUndo ? c.Ink : c.Faint, FontWeight::Regular, kGridW - 44);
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
    ui.Rect(kCardX, kCardY, kCardW, kCardH, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, kCardX + 28, kCardY + 24, T("Cheats"), 22, c.Ink, FontWeight::Medium);

    if (!Game.HasROM)
    {
        Font.DrawWrapped(ui, kCardX + 28, kCardY + 66, kCardW - 56, T("Cheats belong to a game; the firmware has none."),
                         16, c.Dim);
        return;
    }
    const std::string fileLine = Game.Cheats ? Game.CheatName : TF("%s: no file yet", Game.CheatName.c_str());
    Font.Draw(ui, kCardX + 28, kCardY + 56, fileLine.c_str(), 14, c.Dim, FontWeight::Regular, kCardW - 56);

    const bool on = CheatsOn();
    const float rowX = kCardX + 16, rowW = kCardW - 32, right = rowX + rowW - 20;
    ui.PushClip(kCardX, kCheatTop - 6, kCardW, CheatViewHeight() + 12);
    for (int i = 0; i < (int)CheatRows.size(); i++)
    {
        const CheatRow& r = CheatRows[i];
        const float y = kCheatTop + r.Y - CheatScroll;
        if (y + r.H < kCheatTop - 6)
            continue;
        if (y > kCheatBottom)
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

    // Scroll position.
    const float view = CheatViewHeight(), content = CheatContentHeight();
    if (content > view)
    {
        const float barH = std::max(40.f, view * view / content);
        const float barY = kCheatTop + (view - barH) * (CheatScroll / (content - view));
        ui.Rect(kCardX + kCardW - 10, kCheatTop, 4, view, c.Line, 2);
        ui.Rect(kCardX + kCardW - 10, barY, 4, barH, c.Faint, 2);
    }

    // About the selected row.
    ui.Rect(kCardX + 28, kCheatBottom + 10, kCardW - 56, 1, c.Line);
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
    Font.DrawWrapped(ui, kCardX + 28, kCheatBottom + 22, kCardW - 56, about.c_str(), 15, c.Dim);
}

void GameMenu::DrawDisplay(UiRender& ui, bool focused)
{
    const Palette& c = Theme::Colors();
    const float x = kDisplayX, w = kDisplayW;
    const float h = 92 + kDisplayCount * kRowStep + 150;
    ui.Rect(x, kCardY, w, h, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, x + 24, kCardY + 24, T("Display"), 22, c.Ink, FontWeight::Medium);
    const bool perGame = !Game.GameKey.empty();
    Font.Draw(ui, x + 24, kCardY + 56, T(perGame ? "For this game" : "For all games"), 14,
              perGame ? c.Accent : c.Dim);

    const float rowX = x + 12, rowW = w - 24, right = rowX + rowW - 16;
    for (int i = 0; i < kDisplayCount; i++)
    {
        const SettingId id = kDisplayRows[i];
        const SettingDef& d = Setting(id);
        const float y = kCardY + 92 + i * kRowStep;
        const bool selected = focused && i == DisplaySel && !Prompt.Open;
        if (selected)
        {
            ui.Rect(rowX, y, rowW, kRowH, c.Selection, 12);
            ui.Outline(rowX - 3, y - 3, rowW + 6, kRowH + 6, c.Accent, 15, 3);
        }
        const bool own = perGame && Cfg.Overrides(id, Game.GameKey);
        if (own)
            ui.Rect(rowX + 8, y + kRowH / 2 - 3, 6, 6, c.Accent, 3);
        const int v = DisplayValue(id);
        const u32 valueInk = (perGame && !own) ? c.Dim : c.Accent;

        float valueLeft;
        if (d.Type == SettingType::Toggle)
        {
            DrawToggle(ui, right, y, kRowH, v != 0, perGame && !own);
            valueLeft = right - 50;
        }
        else
        {
            const std::string value = d.Label(v);
            float vx = right;
            if (selected)
            {
                vx -= Font.Measure(kChevronRight, 22, FontWeight::Medium);
                Font.Draw(ui, vx, y + 13, kChevronRight, 22, c.Accent, FontWeight::Medium);
                vx -= 10;
            }
            vx -= Font.Measure(value.c_str(), 16, FontWeight::Medium);
            Font.Draw(ui, vx, y + 18, value.c_str(), 16, valueInk, FontWeight::Medium);
            if (selected)
            {
                vx -= 10 + Font.Measure(kChevronLeft, 22, FontWeight::Medium);
                Font.Draw(ui, vx, y + 13, kChevronLeft, 22, c.Accent, FontWeight::Medium);
            }
            valueLeft = vx;
        }
        Font.Draw(ui, rowX + 20, y + 17, T(d.Name), 17, c.Ink, FontWeight::Regular,
                  std::max(40.f, valueLeft - rowX - 20 - 10));
    }

    const float ty = kCardY + 92 + kDisplayCount * kRowStep + 12;
    const char* text = T(perGame
        ? "Seen at once on the game behind. The dots mark this game's own values; Y goes back to the value of "
          "all games. The rest is in Settings."
        : "Seen at once on the game behind. The rest is in Settings.");
    Font.DrawWrapped(ui, x + 24, ty, w - 48, text, 14, c.Dim);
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
    ui.Rect(kCardX, kCardY, kCardW, kCardH, WithAlpha(c.Panel, 0xF4), 18);
    Font.Draw(ui, kCardX + 28, kCardY + 24, T("GBA slot"), 22, c.Ink, FontWeight::Medium);
    if (!Gba.Available)
    {
        Font.DrawWrapped(ui, kCardX + 28, kCardY + 66, kCardW - 56,
                         T("The DSi has no GBA slot. Set Console to DS in Settings > Emulation to use one."), 16,
                         c.Dim);
        return;
    }
    const bool perGame = !Game.GameKey.empty();
    Font.Draw(ui, kCardX + 28, kCardY + 56, T(perGame ? "For this game" : "For all games"), 14,
              perGame ? c.Accent : c.Dim);

    const float rowX = kCardX + 16, rowW = kCardW - 32;
    const int choice = GbaChoice();
    const bool own = perGame && Cfg.Overrides(SettingId::GbaSlot, Game.GameKey);
    const int rows = GbaRowCount();
    for (int i = 0; i < rows; i++)
    {
        const float y = kCardY + 92 + i * kRowStep;
        const bool selected = focused && i == GbaSel && !Prompt.Open;
        switch (GbaRowAt(i))
        {
        case GbaRow::Cart:
            if (own)
                ui.Rect(rowX + 8, y + kRowH / 2 - 3, 6, 6, c.Accent, 3);
            DrawValueRow(ui, rowX, y, rowW, T("Cartridge"), GbaSlotLabel(choice, Game.GameKey), selected, true,
                         (perGame && !own) ? c.Dim : c.Accent);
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
    float ty = kCardY + 92 + rows * kRowStep + 10;
    ui.Rect(kCardX + 28, ty, kCardW - 56, 1, c.Line);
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
    ty = Font.DrawWrapped(ui, kCardX + 28, ty, kCardW - 56, state.c_str(), 17, ink) + 12;

    // Auto has its own help, then that of the add-on it puts in.
    int shown = choice;
    if (choice == kGbaAuto)
    {
        ty = Font.DrawWrapped(ui, kCardX + 28, ty, kCardW - 56,
                              T("Puts in the add-on this game is known to use: the Rumble Pak, the Memory Expansion "
                                "Pak or the Guitar Grip. For other games the slot stays empty; a solar sensor or a "
                                "GBA game you choose yourself."),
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
    default:
        break;
    }
    if (*help)
        ty = Font.DrawWrapped(ui, kCardX + 28, ty, kCardW - 56, T(help), 15, c.Dim) + 10;
    Font.DrawWrapped(ui, kCardX + 28, ty, kCardW - 56,
                     T("Most games look at the GBA slot only when they start: reset after a change."), 15, c.Dim);
}

void GameMenu::DrawFooter(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, kFooterY, UiRender::kWidth, kFooterH, WithAlpha(c.Sidebar, 0xF4));
    ui.Rect(0, kFooterY, UiRender::kWidth, 1, c.Line);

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
    else if (FocusOn == Focus::Page && Selected == Entry::GbaSlot)
    {
        const GbaRow row = GbaRowAt(GbaSel);
        add("A", row == GbaRow::Rom ? "Choose" : "Change", HidNpadButton_A);
        if (row == GbaRow::Cart && !Game.GameKey.empty() && Cfg.Overrides(SettingId::GbaSlot, Game.GameKey))
            add("Y", "Use all games", HidNpadButton_Y);
        add("B", "Back", HidNpadButton_B);
    }
    else if (FocusOn == Focus::Page && Selected == Entry::Display)
    {
        add("A", "Change", HidNpadButton_A);
        if (!Game.GameKey.empty() && Cfg.Overrides(kDisplayRows[DisplaySel], Game.GameKey))
            add("Y", "Use all games", HidNpadButton_Y);
        add("B", "Back", HidNpadButton_B);
    }
    else
    {
        add("A", Selected == Entry::Continue ? "Continue" : "Choose", HidNpadButton_A);
        add("B", "Continue", HidNpadButton_B);
    }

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
    Font.Draw(ui, 28, kFooterY + 17, message ? Message.c_str() : T("Paused: the game waits while the menu is open"), 16,
              message ? (MessageWarn ? c.Warn : c.Accent) : c.Dim, FontWeight::Regular, std::max(0.f, right - 28 - 16));
}

void GameMenu::DrawDialog(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, UiRender::kWidth, UiRender::kHeight, 0x80000000);

    // Taller when the text needs more than its three lines (translations).
    const float w = 580;
    const float textH = Font.WrappedHeight(w - 64, Prompt.Text.c_str(), 16);
    const float h = std::max(236.f, 70 + textH + 16 + 46 + 28), x = (UiRender::kWidth - w) / 2,
                y = (UiRender::kHeight - h) / 2 - 20;
    ui.Rect(x, y, w, h, c.Panel, 20);
    Font.Draw(ui, x + 32, y + 28, Prompt.Title.c_str(), 22, c.Ink, FontWeight::Medium, w - 64);
    Font.DrawWrapped(ui, x + 32, y + 70, w - 64, Prompt.Text.c_str(), 16, c.Dim);

    const char* labels[2] = {Prompt.Cancel.empty() ? T("Cancel") : Prompt.Cancel.c_str(), Prompt.Confirm.c_str()};
    // As wide as the longer label needs (translations run longer).
    const float bw = std::max({160.f, Font.Measure(labels[0], 17, FontWeight::Medium) + 40,
                               Font.Measure(labels[1], 17, FontWeight::Medium) + 40}),
                bh = 46, by = y + h - 28 - bh;
    Prompt.ButtonW = bw;
    Prompt.ButtonH = bh;
    Prompt.ButtonY = by;
    for (int i = 0; i < 2; i++)
    {
        const float bx = x + w - 32 - bw - (1 - i) * (bw + 16);
        Prompt.ButtonX[i] = bx;
        const bool sel = Prompt.Choice == i;
        ui.Rect(bx, by, bw, bh, sel ? c.Chip : c.Active, bh / 2);
        if (sel)
            ui.Outline(bx - 3, by - 3, bw + 6, bh + 6, c.Accent, bh / 2 + 3, 3);
        const float lw = Font.Measure(labels[i], 17, FontWeight::Medium);
        Font.Draw(ui, bx + (bw - lw) / 2, by + 12, labels[i], 17, sel ? c.ChipInk : (i == 1 ? c.Warn : c.Ink),
                  FontWeight::Medium);
    }
}

void GameMenu::DrawBusy(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, UiRender::kWidth, UiRender::kHeight, 0x80000000);
    const float w = 460, h = 110, x = (UiRender::kWidth - w) / 2, y = (UiRender::kHeight - h) / 2 - 20;
    ui.Rect(x, y, w, h, c.Panel, 20);
    const float tw = std::min(w - 48, Font.Measure(Busy.c_str(), 20, FontWeight::Medium));
    Font.Draw(ui, x + (w - tw) / 2, y + 28, Busy.c_str(), 20, c.Ink, FontWeight::Medium, w - 48);
    const char* wait = T("One moment");
    const float ww = std::min(w - 48, Font.Measure(wait, 15));
    Font.Draw(ui, x + (w - ww) / 2, y + 64, wait, 15, c.Dim, FontWeight::Regular, w - 48);
}

}

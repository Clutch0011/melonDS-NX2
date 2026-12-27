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

#ifndef SWITCH2_GAMEMENU_H
#define SWITCH2_GAMEMENU_H

#include <array>
#include <memory>
#include <string>
#include <vector>

#include <switch/types.h>

#include "Achievements.h"
#include "Config.h"
#include "Question.h"
#include "SaveStates.h"
#include "TouchScroll.h"
#include "UiRender.h"

namespace melonDS { struct ARCode; struct ARCodeCat; class ARCodeFile; }

namespace Switch2
{

class UiFont;
struct IconAnimation;

// The menu over the paused game (the Menu hotkey): a list on the left
// (Continue, Save states, Cheats, Achievements, Close lid, Reset, Display,
// GBA slot, Settings, Close game) and, on the right, the page of the selected
// entry: the eight save state slots with their pictures, the cheat codes, the
// game's achievements, a few display settings (seen at once on the game
// behind), the GBA slot, or a line about the entry. With the Switch held in portrait (Settings > Display
// > Switch position) the list is at the bottom, over the game, and a page
// takes the list's place while it is open. Controller and touch. It does
// nothing to the console itself: Update returns what to do, and the caller
// reports back (SetSlot, SetMessage...).
class GameMenu
{
public:
    enum class Action
    {
        None,
        Continue,        // close the menu; the game goes on
        SaveSlot,        // save a state in Slot()
        LoadSlot,        // load the state of Slot()
        DeleteSlot,      // delete the state of Slot()
        UndoLoad,        // back to the state before the last load
        ToggleLid,
        Reset,
        CloseGame,
        OpenSettings,    // this game's settings screen
        SettingsChanged, // a display setting or the cheats switch changed: apply
        CheatsChanged,   // a code was switched: apply the codes, save the file
        ImportCheats,    // read this game's codes from usrcheat.dat (Emulator::ImportCheats)
        GbaChanged,      // the GBA slot's setting changed: put its cartridge in (SetGba after)
        PickGbaRom,      // choose the GBA game's ROM (GbaPicker), then GbaChanged's work
        SolarChanged,    // the solar sensor's light changed: SolarLevel()
    };

    // The GBA slot as the console has it.
    struct GbaView
    {
        bool Available = false; // the console has one (a DS, not a DSi)
        std::string Inserted;   // what is in it, as shown; empty when nothing is
        std::string Error;      // why the chosen cartridge is not in it
        int Solar = -1;         // the light on a solar sensor (0 to 10), -1 without one
    };

    struct GameInfo
    {
        std::string GameKey;      // Config::GameKey, empty for the firmware
        std::string Title;
        std::string Detail;       // the header's second line
        const u8* Icon = nullptr; // 32x32 RGBA, or null
        std::shared_ptr<const IconAnimation> Animation; // instead of Icon, or null
        bool HasROM = false;      // save states and cheats need one
        std::string StateName;    // "<ROM name>.ml1", for the help text
        melonDS::ARCodeFile* Cheats = nullptr;
        std::string CheatName;    // "<ROM name>.mch"
    };

    GameMenu(UiFont& font, Config& config) : Font(font), Cfg(config) {}
    ~GameMenu();
    GameMenu(const GameMenu&) = delete;
    GameMenu& operator=(const GameMenu&) = delete;

    void Open(const GameInfo& info);
    // Frees the pictures (GL textures).
    void Close();

    // What a slot (1 ... SaveStates::kSlots) holds.
    void SetSlot(int slot, const SaveStates::SlotInfo& info);
    void SetUndo(bool available) { CanUndo = available; }
    void SetLid(bool closed) { LidClosed = closed; }
    // The way the Switch is held (View::Turn): portrait has a shape of its
    // own. A touch that began before the turn does nothing more.
    void SetTurn(int turn);
    // A line in the footer for a few seconds ("Saved in slot 3").
    void SetMessage(const std::string& text, bool warn = false);
    // While set, the menu shows only this ("Saving in slot 3...") and takes
    // no input; an empty text ends it.
    void SetBusy(const std::string& text) { Busy = text; }
    // The game's cheat file after an import (it may be a new one).
    void SetCheats(melonDS::ARCodeFile* cheats);
    void SetGba(const GbaView& view);
    // The game's achievements, or why there are none: at Open, and again when
    // their state is another one.
    void SetAchievements(Achievements::List list);
    Achievements::GameState AchievementsState() const { return Ach.State; }
    // The light chosen after SolarChanged.
    int SolarLevel() const { return Gba.Solar; }

    // One frame of input: buttons pressed and held, the touch in logical
    // pixels (UiRender), all as the player sees them (View, TurnDirections).
    Action Update(u64 down, u64 held, bool touching, float touchX, float touchY);
    // The slot of the last SaveSlot, LoadSlot or DeleteSlot.
    int Slot() const { return ActionSlot; }

    void Render(UiRender& ui);

private:
    enum class Entry
    {
        Continue, SaveStates, Cheats, Achievements, Lid, Reset, Display, GbaSlot, Settings, CloseGame, Count
    };
    enum class Focus { Entries, Page };

    struct SlotView
    {
        bool Exists = false;
        u64 SavedAt = 0;
        UiTexture Picture;
    };

    struct CheatRow
    {
        enum Kind { Master, Import, Header, Code } Type = Code;
        std::string Name;
        melonDS::ARCode* CodePtr = nullptr;
        melonDS::ARCodeCat* Cat = nullptr; // the code's category, null at the top level
        float Y = 0, H = 0;                // within the list
    };

    // A heading, or an achievement: as high as its text needs (Layout).
    struct AchRow
    {
        const Achievements::Section* Header = nullptr;
        const Achievements::Item* Item = nullptr;
        std::string Points, Side; // on the right; Side: how far it is, or when it was unlocked
        float TextW = 0;          // for the title and the description
        float Y = 0, H = 0;       // within the list
    };

    struct Dialog : Question
    {
        Action OnConfirm = Action::None;
        int SlotNum = 0;
    };

    struct Hint
    {
        const char* Key;
        const char* Label;
        u64 Button;
        float X, Y, W, H;
    };

    // The slot index used for "Undo load" in the slot grid.
    static constexpr int kUndoCell = SaveStates::kSlots;

    struct Box
    {
        float X = 0, Y = 0, W = 0, H = 0;
        bool Has(float x, float y) const { return x >= X && x < X + W && y >= Y && y < Y + H; }
    };

    // Where everything is, in logical pixels of the screen as it is held
    // now: for drawing and for touch.
    struct Shape
    {
        bool Tall = false; // portrait
        float W = 0, H = 0;
        Box Panel;         // the entries, below the game's icon and title
        float EntryTop = 0;
        Box Card;          // the page
        Box Footer;
        float HintY = 0, MessageY = 0;
        // The slot grid, and its Undo load: a row of its own below the
        // grid, or (portrait) the cell after the last slot.
        int Columns = 0;
        float GridX = 0, GridY = 0, CellW = 0, CellStepX = 0;
        Box Undo;
        float ListTop = 0, ListBottom = 0; // the rows of a page that scrolls (Cheats, Achievements)
    };
    Shape Layout(Entry page) const;
    Shape Layout() const { return Layout(Selected); }
    bool Portrait() const { return Turn & 1; }
    // Whether the list is on screen, and the selected entry's page: both in
    // landscape, one of them in portrait.
    bool ListShown() const { return !Portrait() || FocusOn == Focus::Entries; }
    bool PageShown() const { return !Portrait() || FocusOn == Focus::Page; }

    // One frame of input, without the menu sound (Update adds it).
    Action UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY);
    // Where the cursor is and what a button changes, to hear when the cursor
    // moves or a button does something (UiSound).
    std::array<int, 9> MenuState() const;
    Action Activate(Entry entry);
    Action UpdateStates(u64 down, u64 nav);
    Action UpdateCheats(u64 down, u64 nav);
    Action UpdateAchievements(u64 down, u64 nav);
    Action UpdateDisplay(u64 down, u64 nav);
    Action UpdateGba(u64 down, u64 nav);
    // The GBA page's rows: the cartridge, then its ROM (a GBA game) or the
    // sunlight (a solar sensor) when there is one.
    enum class GbaRow { Cart, Rom, Sun, None };
    GbaRow GbaRowAt(int row) const;
    int GbaRowCount() const;
    int GbaChoice() const;
    // A DS, and a game (cartridges are chosen for one game, see
    // Config::AllowedForAllGames).
    bool GbaUsable() const { return Gba.Available && !Game.GameKey.empty(); }
    Action ChangeGba(int row, int direction, bool wrap);
    // Leaving the GBA page after the slot changed: offer a reset.
    Action LeaveGba();
    Action UpdateDialog(u64 down, u64 nav);
    void Ask(const std::string& title, const std::string& text, const std::string& confirm, Action action, int slot);
    Action ToggleCheat(int row);
    int CheatCount() const;
    bool ChangeDisplay(int row, int direction, bool wrap);
    // Switch position while Auto-rotate is on, and Layout in portrait, where
    // every layout is stacked (SetupLayout).
    bool DisplayLocked(SettingId id) const;
    // What to show for a Display setting, locked or not.
    std::string DisplayLabel(SettingId id) const;
    int DisplayValue(SettingId id) const;
    bool CheatsOn() const;
    bool PageFocusable(Entry entry) const;
    int SavedCount() const;
    void BuildCheatRows();
    void SelectCheat(int row);
    void KeepCheatVisible();
    float CheatViewHeight() const;
    float CheatContentHeight() const;
    float CheatMaxScroll() const;
    // Moves the list's target so that the rows from top to bottom show.
    void KeepVisible(float top, float bottom, float& target, float view, float max);
    void DrawScrollBar(UiRender& ui, const Shape& g, float scroll, float content);
    bool AchUsable() const { return Ach.State == Achievements::GameState::Ready && Ach.Count; }
    // Why there is no list.
    std::string AchNote() const;
    void BuildAchRows();
    void SelectAch(int row);
    void KeepAchVisible();
    float AchViewHeight() const;
    float AchContentHeight() const { return AchRows.empty() ? 0 : AchRows.back().Y + AchRows.back().H; }
    float AchMaxScroll() const;
    void HandleTouch(bool touching, float x, float y, Action& action);
    void Tap(float x, float y, Action& action);

    void DrawEntries(UiRender& ui);
    void DrawStates(UiRender& ui, bool focused);
    void DrawCheats(UiRender& ui, bool focused);
    void DrawAchievements(UiRender& ui, bool focused);
    void DrawDisplay(UiRender& ui, bool focused);
    void DrawGba(UiRender& ui, bool focused);
    // A row of a setting: its name, and its value with chevrons when
    // selected (or a single one for a row that opens something).
    void DrawValueRow(UiRender& ui, float x, float y, float w, const char* name, const std::string& value,
                      bool selected, bool chevrons, u32 valueInk);
    void DrawNote(UiRender& ui, const char* title, const std::string& text);
    void DrawCard(UiRender& ui, const Shape& s, const char* title);
    void DrawFooter(UiRender& ui);
    void DrawBusy(UiRender& ui);
    void DrawToggle(UiRender& ui, float right, float y, float h, bool on, bool dim);

    UiFont& Font;
    Config& Cfg;
    GameInfo Game;
    UiTexture Icon;
    SlotView Slots[SaveStates::kSlots];
    bool CanUndo = false;
    bool LidClosed = false;
    int Turn = 0;

    Entry Selected = Entry::Continue;
    Focus FocusOn = Focus::Entries;
    int SlotSel = 0;
    int CheatSel = 0;
    int DisplaySel = 0;
    int GbaSel = 0;
    GbaView Gba;
    std::string GbaAtEntry; // Gba.Inserted when the page took the focus
    std::vector<CheatRow> CheatRows;
    float CheatScroll = 0, CheatScrollTarget = 0;

    Achievements::List Ach;
    std::vector<AchRow> AchRows; // point into Ach
    int AchSel = 0;
    float AchScroll = 0, AchScrollTarget = 0;
    float AchScale = 0; // of the font, when the rows were made

    Dialog Prompt;
    std::string Busy;
    std::string Message;
    bool MessageWarn = false;
    u64 MessageUntilMS = 0;
    int ActionSlot = 0;

    int RepeatFrames = 0;
    u64 PendingDown = 0;
    TouchScroll Touch;
    std::vector<Hint> Hints;
};

}

#endif

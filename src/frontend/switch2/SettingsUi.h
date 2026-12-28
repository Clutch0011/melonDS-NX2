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

#ifndef SWITCH2_SETTINGSUI_H
#define SWITCH2_SETTINGSUI_H

#include <array>
#include <string>
#include <vector>

#include <switch/types.h>

#include "Achievements.h"
#include "ButtonMap.h"
#include "Config.h"
#include "Emulator.h"
#include "Lang.h"
#include "Question.h"
#include "TouchScroll.h"

namespace Switch2
{

class UiFont;
class UiRender;

// What the settings screen needs to know about the console and the build.
struct SettingsContext
{
    bool JITAvailable = false;
    bool ClockAvailable = false;    // the CPU clock can be set
    bool GpuClockAvailable = false; // the GPU clock can be set
    BiosStatus Bios;
    // Opened from the in-game menu: the console settings then wait for the
    // next start.
    bool InGame = false;
};

// The settings screen, a screen of its own in two levels: first only the
// categories (Emulation, Display, ...), then the chosen category's settings
// with help for the selected one on the right (and a picture of the screen
// layout, or of what the buttons do). A toggles a switch, opens the
// list of a choice, or opens a small box under a number to adjust it. For
// all games, or for one game, whose own values then override those of all
// games. Controller and touch. Changes go to the Config at once; the caller
// saves it when the screen closes. With the Switch held in portrait the help
// is below the list.
class SettingsScreen
{
public:
    // PickGbaRom: A on the GBA game row; the caller shows the list of GBA
    // ROMs (GbaPicker) and gives the choice to SetGbaRom.
    // LogIn, LogOut: of RetroAchievements, on the account's row.
    // TypeText: A on a row that is a text; the caller opens the keyboard with
    // AskedText and gives what was typed to SetText.
    enum class Action { None, Changed, Close, PickGbaRom, LogIn, LogOut, TypeText };

    SettingsScreen(UiFont& font, Config& config) : Font(font), Cfg(config) {}

    // game: Config::GameKey of the game, empty for all games; title: shown.
    void Open(const std::string& game, const std::string& title, const SettingsContext& context);

    // The category list is also the library's Settings page in portrait,
    // where the caller goes back and forth between the two: whether it is
    // shown, the selected category, selecting one (a touch that is down does
    // nothing more), and opening one at once.
    bool AtCategories() const { return Shown == Level::Home; }
    int SelectedCategory() const { return Category; }
    void SelectCategory(int index);
    void EnterCategory(int index);

    // The way the Switch is held (View::Turn): portrait has a shape of its
    // own. A touch that began before the turn does nothing more. padTurn: how
    // far the directions turn (Turn buttons too).
    void SetTurn(int turn, int padTurn);

    // One frame of input: the touch in logical pixels (UiRender) as the
    // player sees them (View); the buttons as they are on the console, since
    // a binding is set to them, and Button layout shows them.
    Action Update(u64 down, u64 held, bool touching, float touchX, float touchY);
    void Render(UiRender& ui);

    const std::string& Game() const { return GameKeyName; }

    // The RetroAchievements account as it is now; each frame.
    void SetAccount(const Achievements::Account& account);

    // For the keyboard (AskText), after TypeText, and what it gave.
    struct TextQuestion
    {
        const char* Header;
        std::string Initial;
        int MaxLength;
    };
    TextQuestion AskedText() const;
    void SetText(const std::string& text);

    // This game's GBA ROM (Config::GbaRom), where the list opens.
    std::string GbaRom() const { return Cfg.GbaRom(GameKeyName); }
    // The ROM chosen after PickGbaRom, for this game.
    void SetGbaRom(const std::string& path);

private:
    // The category list, one category's settings, or (from Input) the
    // Joy-Cons with what every button does.
    enum class Level { Home, Category, Map };
    enum class Popup { None, Choice, Number, Date, Palette };

    struct Box
    {
        float X = 0, Y = 0, W = 0, H = 0;
        bool Contains(float x, float y) const { return W > 0 && x >= X && x < X + W && y >= Y && y < Y + H; }
    };

    struct Row
    {
        bool IsSetting = true;
        SettingId Id = SettingId::Count;
        // A button binding (IsSetting is false).
        bool IsBind = false;
        Bind BindId = Bind::Count;
        // The GBA game's ROM, under GBA slot when that is a GBA game: A
        // asks the caller for the list (Action::PickGbaRom).
        bool IsGbaRom = false;
        // A text of the DS user information (Config::UserText): A opens the
        // keyboard (Action::TypeText).
        bool IsText = false;
        Config::UserTextId TextId = Config::UserTextId::Name;
        // The RetroAchievements account: A logs in or out.
        bool IsAccount = false;
        // Opens Level::Map.
        bool IsMap = false;
        // Puts the whole category back (Config::Reset), after a question.
        bool IsReset = false;
        // The name of the rows below it: the cursor passes over it.
        bool IsHeading = false;
        // Rows that only show something (not settings).
        std::string Name, Value, Help, Disabled;
        float Y = 0, H = 0; // from the top of the list (PlaceRows)
    };

    struct Hint
    {
        const char* Key;
        const char* Label;
        u64 Button;
        float X, Y, W, H;
    };

    // Where everything is, in logical pixels of the screen as it is held
    // now: for drawing and for touch.
    struct Shape
    {
        bool Tall = false;    // portrait
        float W = 0, H = 0;
        float ListW = 0;      // the header and the list below it
        float ListBottom = 0; // where the cards and the rows end
        float CardW = 0;
        Box Rows;             // a category's settings scroll in it
        float RowX = 0, RowW = 0, ValueRight = 0; // a row's fill
        Box Help;             // the panel: beside the list, in portrait below it
        float TitleY = 0, TextY = 0; // in it
        Box Preview, Map;     // the pictures in it (DrawPreview, DrawButtons)
        Box Footer;
        float HintY = 0, LeftY = 0; // in portrait what is on its left has a line of its own
    };
    Shape Layout() const;

    void BuildRows();
    void PlaceRows();
    int Value(SettingId id) const;
    void SetValue(SettingId id, int value);
    // Why the setting cannot be changed here; empty when it can.
    std::string DisabledReason(SettingId id) const;
    // How many of a choice's values can be chosen here, and their names:
    // the GBA slot has fewer for all games (Config::AllowedForAllGames).
    int ChoiceCount(const SettingDef& d) const;
    std::string LabelOf(const SettingDef& d, int value, const std::string& game) const;
    bool Overridden(SettingId id) const;
    // With slot as the GBA slot's value, this game has the Guitar Grip in it,
    // whose buttons then do nothing else (false for all games).
    bool HasGuitarGrip(int slot) const;
    ButtonMap::Grip GripShown() const; // on the pictures of the buttons
    BindValues ButtonsShown() const;
    bool Changeable() const; // the selected row is a setting that can change
    bool BindChangeable(Bind bind) const; // here; Menu is for all games only
    void SetBind(Bind bind, u64 buttons); // for all games or this one
    bool Change(int direction, bool wrap); // the selected row; true if it changed
    bool Activate(); // A on the selected row; true if a value changed
    bool ResetSelected();
    void SelectRow(int index);
    void KeepRowVisible();
    float RowTop(int index) const; // on screen
    float MaxScroll() const;
    float RowsHeight() const; // all of them
    void AskReset(); // the selected row's question
    Action ActivateAccount();
    // How many categories there are here: not all for one game.
    int Categories() const;
    int CategoryCount() const; // with the "use all-game settings" entry for one game
    // One frame of input, without the menu sound (Update adds it).
    Action UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY);
    // Where the cursor is and what a button changes, to hear when the cursor
    // moves or a button does something (UiSound).
    std::array<int, 9> MenuState() const;
    Action UpdateHome(u64 down, u64 nav);
    Action UpdateCategory(u64 down, u64 nav);
    Action UpdatePopup(u64 down, u64 nav);
    void ClosePopup(bool apply, Action& action);
    void AddUserText(Config::UserTextId id);
    void StepDate(int direction); // the month or the day in Popup::Date
    void HandleTouch(bool touching, float x, float y, Action& action);
    void Tap(float x, float y, Action& action);
    void TapPopup(float x, float y, Action& action);
    // "Press the buttons" for a binding: waits until the buttons that
    // opened it are released, then takes every button pressed until all are
    // released again. Cancelled after 10 s without a press, or by touch.
    void StartCapture(Bind bind);
    Action UpdateCapture(u64 held, bool touching, float x, float y);
    void DrawCapture(UiRender& ui);
    std::string BindHelp(Bind bind) const;

    void DrawHeader(UiRender& ui);
    void DrawHome(UiRender& ui);
    void DrawRows(UiRender& ui);
    void DrawHelp(UiRender& ui);
    // The Switch with the DS screens on it as the Display settings lay them
    // out, under the help of those settings.
    void DrawPreview(UiRender& ui);
    // The Joy-Cons with the selected row's buttons lit, under the help of
    // the Input settings.
    void DrawButtons(UiRender& ui);
    // At the bottom of the help of GBA slot, when the Guitar Grip is in it:
    // that the buttons change.
    void DrawGripNote(UiRender& ui);
    void DrawFooter(UiRender& ui);
    void DrawPopup(UiRender& ui);

    UiFont& Font;
    Config& Cfg;
    SettingsContext Context;
    std::string GameKeyName; // empty: all games
    std::string GameTitle;

    Level Shown = Level::Home;
    int Category = 0; // the one open, or highlighted in the list
    int Selected = 0;
    float Scroll = 0, ScrollTarget = 0;
    std::vector<Row> Rows;
    Language RowsLanguage = Language::English; // that they were made in
    Question Prompt; // whether to reset the category, or
    bool PromptLogOut = false; // to log out
    Achievements::Account Account;

    int Turn = 0, PadTurn = 0; // SetTurn
    int RepeatFrames = 0;
    u64 Held = 0; // the buttons, for Level::Map
    u64 PendingDown = 0;
    TouchScroll Touch;
    std::vector<Hint> Hints;
    float HelpBottom = 0; // where the selected row's help ends, as last drawn
    float GripNoteTop = 0; // where the last DrawGripNote began
    Box BackBox; // the header: back to the list, or close

    Popup PopupKind = Popup::None;
    int PopupValue = 0;    // the highlighted choice, or the number or day being set
    int PopupField = 0;    // Popup::Date: 0 the month, 1 the day
    Box PopupBox;          // as last drawn, for touch
    float PopupItemsTop = 0;
    Box MinusBox[2], PlusBox[2], NumberBox[2]; // Popup::Date has two lines of them

    enum class CapturePhase { None, WaitRelease, Listen, Hold };
    CapturePhase Capture = CapturePhase::None;
    Bind CaptureBind = Bind::Count;
    u64 CaptureMask = 0;
    u64 CaptureStartMS = 0;
    float CancelX = 0, CancelY = 0, CancelW = 0, CancelH = 0;
};

// What the category list is made of, for the library's page too: a card (no
// arrow on it: only A opens it), and in the panel the category's help and
// the names of its settings, in columns, the last one at bottom at most. note:
// after the help.
void DrawSettingsCard(UiRender& ui, UiFont& font, float x, float y, float w, float h, const char* name,
                      const char* help, u32 ink, u32 helpInk, bool focused);
void DrawCategoryContents(UiRender& ui, UiFont& font, SettingCategory category, float x, float titleY, float textY,
                          float w, int columns, float bottom, const char* note = nullptr);

}

#endif

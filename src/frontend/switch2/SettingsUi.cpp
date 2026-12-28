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

#include "SettingsUi.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>

#include <switch.h>

#include "ButtonMap.h"
#include "Display.h"
#include "GbaAuto.h"
#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiRender.h"
#include "UiSound.h"
#include "Util.h"
#include "View.h"

namespace Switch2
{

namespace
{

// Layout, in logical pixels of the 1280x720 screen, or of the 720x1280 one in
// portrait (kTall...); see SettingsScreen::Layout. The help panel on the
// right is where the library's detail panel is.
constexpr float kHelpX = 820;
constexpr float kHelpMargin = 32;
constexpr float kFooterH = 56;
constexpr float kHeaderH = 84;
// The category list: one card per category.
constexpr float kCardX = 36;
constexpr float kCardsTop = 100;
constexpr float kCardH = 66;
constexpr float kCardStep = 74;
// A category's settings.
constexpr float kRowsX = 20;
constexpr float kRowsTop = 92;
constexpr float kRowH = 56;
constexpr float kRowStep = 62;
constexpr float kHeadingH = 44; // the name of the rows below it
constexpr float kResetGap = 16; // above the last row, which resets the others
// The picture of the screens at the bottom of the help panel (DrawPreview):
// below the longest help of its settings in every language (333).
constexpr float kPreviewH = 310;
// The picture of the buttons, in the same place but a little higher: below
// the longest help of the Input settings.
constexpr float kMapH = 334;
// Portrait: the help is below eight rows, as high as its text and a picture
// need.
constexpr float kTallFooterH = 92;
constexpr float kTallHelpY = 600;
constexpr float kTallHomeHelpY = 668; // below the eight cards of a game's settings
constexpr float kTallRowsX = 12;
// Pop-ups under a row.
constexpr float kItemH = 46;
constexpr float kPopupPad = 6;
constexpr float kPaletteCell = 56; // four in a row, as in the DS's own settings
constexpr int kPaletteColumns = 4;
constexpr float kNumberLineH = 62;  // a line of - value + in Popup::Date

constexpr int kRepeatDelay = 15;
constexpr int kRepeatRate = 5;

constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight;

constexpr int kCategories = (int)SettingCategory::Count;

// The cards of the category list, down to bottom: closer together when the
// usual size does not fit (a game's settings add "use all-game settings" to
// the categories).
struct CardLayout
{
    float H, Step;
};
CardLayout Cards(int count, float bottom)
{
    if (kCardsTop + (count - 1) * kCardStep + kCardH <= bottom)
        return {kCardH, kCardStep};
    return {62, 68};
}
constexpr u64 kCaptureTimeoutMS = 10000;

const char* kChevronLeft = "\xE2\x80\xB9";  // U+2039

// The settings DrawPreview shows, and Turn buttons too, so that the picture
// stays while the cursor moves over them.
bool InPreview(SettingId id)
{
    return id >= SettingId::AutoRotate && id <= SettingId::IntegerScaling;
}

// Where the DS screens are on the view, in its pixels.
struct PlacedScreen
{
    bool Bottom;
    float X, Y, W, H;
    bool operator==(const PlacedScreen& o) const
    {
        return Bottom == o.Bottom && X == o.X && Y == o.Y && W == o.W && H == o.H;
    }
};
std::vector<PlacedScreen> PlaceScreens(const DisplaySettings& display, const View& view, ScreenSizing autoSizing)
{
    ScreenLayout layout;
    SetupLayout(layout, display, view, autoSizing);
    float m[kMaxScreenTransforms][6];
    int kind[kMaxScreenTransforms];
    const int n = layout.GetScreenTransforms(m[0], kind);
    std::vector<PlacedScreen> out;
    for (int i = 0; i < n; i++)
    {
        // Two opposite corners of the DS screen, turned by quarter turns.
        const float x0 = m[i][4], y0 = m[i][5];
        const float x1 = 256 * m[i][0] + 192 * m[i][2] + x0, y1 = 256 * m[i][1] + 192 * m[i][3] + y0;
        out.push_back({kind[i] == 1, std::min(x0, x1), std::min(y0, y1), fabsf(x1 - x0), fabsf(y1 - y0)});
    }
    return out;
}

// A small triangle pointing down: a choice opens a list.
void DrawCaret(UiRender& ui, float x, float y, u32 color)
{
    ui.Rect(x, y, 10, 2, color);
    ui.Rect(x + 2, y + 2, 6, 2, color);
    ui.Rect(x + 4, y + 4, 2, 2, color);
}

}

void SettingsScreen::Open(const std::string& game, const std::string& title, const SettingsContext& context)
{
    GameKeyName = game;
    GameTitle = title;
    Context = context;
    // The list of categories first, the last one used highlighted.
    Shown = Level::Home;
    Category = std::clamp(Category, 0, CategoryCount() - 1);
    PopupKind = Popup::None;
    Prompt = Question();
    RepeatFrames = 0;
    PendingDown = 0;
    Touch.Reset();
    Rows.clear();
    Selected = 0;
    Scroll = ScrollTarget = 0;
}

void SettingsScreen::SetTurn(int turn, int padTurn)
{
    PadTurn = padTurn;
    if (turn == Turn)
        return;
    Turn = turn;
    Touch.Interrupt();
    // The list has another height now.
    KeepRowVisible();
    Scroll = ScrollTarget;
}

SettingsScreen::Shape SettingsScreen::Layout() const
{
    Shape s;
    s.Tall = Turn & 1;
    s.W = s.Tall ? UiRender::kHeight : UiRender::kWidth;
    s.H = s.Tall ? UiRender::kWidth : UiRender::kHeight;

    // Portrait: what the footer says has a line of its own above the hints,
    // as in the in-game menu.
    const float footerH = s.Tall ? kTallFooterH : kFooterH;
    s.Footer = {0, s.H - footerH, s.W, footerH};
    s.HintY = s.Footer.Y + (s.Tall ? 50 : 15);
    s.LeftY = s.Footer.Y + (s.Tall ? 14 : 17);

    const float tallHelpY = Shown == Level::Home && !GameKeyName.empty() ? kTallHomeHelpY : kTallHelpY;
    if (s.Tall)
        s.Help = {0, tallHelpY, s.W, s.Footer.Y - tallHelpY};
    else
        s.Help = {kHelpX, 0, s.W - kHelpX, s.Footer.Y};
    s.TitleY = s.Help.Y + (s.Tall ? 22 : 40);
    s.TextY = s.Help.Y + (s.Tall ? 60 : 84);
    const float bottom = s.Footer.Y - 8;
    s.Preview = {s.Help.X + 12, bottom - kPreviewH, s.Help.W - 24, kPreviewH};
    s.Map = {s.Help.X + 6, bottom - kMapH, s.Help.W - 12, kMapH};

    s.ListW = s.Tall ? s.W : kHelpX;
    s.ListBottom = (s.Tall ? s.Help.Y : s.Footer.Y) - 8;
    s.CardW = s.ListW - 2 * kCardX;
    const float rowsX = s.Tall ? kTallRowsX : kRowsX;
    s.Rows = {rowsX, kRowsTop, s.ListW - rowsX - (s.Tall ? rowsX : 8), s.ListBottom - kRowsTop};
    s.RowX = s.Rows.X + 16;
    s.RowW = s.Rows.W - 32;
    s.ValueRight = s.RowX + s.RowW - 20;
    return s;
}

int SettingsScreen::Categories() const
{
    return kCategories;
}

int SettingsScreen::CategoryCount() const
{
    return Categories() + (GameKeyName.empty() ? 0 : 1);
}

int SettingsScreen::Value(SettingId id) const
{
    return GameKeyName.empty() ? Cfg.Get(id) : Cfg.Get(id, GameKeyName);
}

void SettingsScreen::SetValue(SettingId id, int value)
{
    if (GameKeyName.empty())
        Cfg.Set(id, value);
    else
        Cfg.SetGame(id, GameKeyName, value);
}

bool SettingsScreen::Overridden(SettingId id) const
{
    return Cfg.Overrides(id, GameKeyName);
}

std::string SettingsScreen::DisabledReason(SettingId id) const
{
    const SettingDef& d = Setting(id);
    if (!GameKeyName.empty() && !d.PerGame)
        return T("This one applies to every game: change it in Settings in the main menu.");

    switch (id)
    {
    case SettingId::JIT:
        if (!Context.JITAvailable)
            return T("This build has no JIT recompiler.");
        break;
    case SettingId::JITBlockSize:
    case SettingId::JITBranch:
    case SettingId::JITLiteral:
        if (!Context.JITAvailable)
            return T("This build has no JIT recompiler.");
        if (!Value(SettingId::JIT))
            return T("Turn the JIT recompiler on first.");
        break;
    case SettingId::DirectBoot:
    {
        const bool dsi = Value(SettingId::Console) == kConsoleDSi;
        if (!Context.Bios.CanBootFirmware(dsi))
            return TF("Games always start directly: going through the %s menu needs %s in %s.", dsi ? "DSi" : "DS",
                      Context.Bios.Missing(dsi).c_str(), kDataDir);
        break;
    }
    case SettingId::GbaSlot:
        if (Value(SettingId::Console) == kConsoleDSi)
            return T("The DSi has no GBA slot: set Console to DS first.");
        break;
    case SettingId::SwitchPosition:
        if (Value(SettingId::AutoRotate))
            return T("Turn Auto-rotate off first.");
        break;
    case SettingId::RenderScale:
        if (Value(SettingId::Renderer) == kRendererSoftware)
            return T("The software renderer draws at the DS's own resolution: choose OpenGL first.");
        break;
    case SettingId::BetterPolygons:
    case SettingId::EdgeMarking:
        if (Value(SettingId::Renderer) != kRendererOpenGL)
            return T("Only for the OpenGL renderer.");
        break;
    case SettingId::CpuClock:
        if (!Context.ClockAvailable)
            return T("The CPU clock cannot be changed: the clock service did not open.");
        break;
    case SettingId::GpuClock:
        if (!Context.GpuClockAvailable)
            return T("The GPU clock cannot be changed: the clock service did not open.");
        break;
    case SettingId::OverlayDetails:
        if (!Value(SettingId::Overlay))
            return T("Turn the performance overlay on first.");
        break;
    case SettingId::Achievements:
        if (Account.Now != Achievements::Account::State::LoggedIn)
            return T("Log in to an account first.");
        break;
    case SettingId::AchievementProgress:
    case SettingId::UnlockSound:
        if (Account.Now != Achievements::Account::State::LoggedIn)
            return T("Log in to an account first.");
        if (!Value(SettingId::Achievements))
            return T("Turn achievements on first.");
        break;
    default:
        break;
    }
    return "";
}

bool SettingsScreen::HasGuitarGrip(int slot) const
{
    if (GameKeyName.empty() || Value(SettingId::Console) == kConsoleDSi)
        return false;
    return (slot == kGbaAuto ? AutoGbaAddon(GameKeyName) : slot) == kGbaGuitar;
}

ButtonMap::Grip SettingsScreen::GripShown() const
{
    if (GameKeyName.empty())
        return ButtonMap::Grip::AllGames;
    return HasGuitarGrip(Value(SettingId::GbaSlot)) ? ButtonMap::Grip::In : ButtonMap::Grip::Out;
}

BindValues SettingsScreen::ButtonsShown() const
{
    return WithPointer(Cfg.EffectiveBinds(GameKeyName), Value(SettingId::StickPointer) != 0);
}

static bool SomeApplyAtNextStart(SettingCategory category)
{
    for (int i = 0; i < (int)SettingId::Count; i++)
        if (Setting((SettingId)i).Category == category && AppliesAtNextStart((SettingId)i))
            return true;
    return false;
}

void SettingsScreen::BuildRows()
{
    Rows.clear();
    RowsLanguage = UiLanguage();
    if (Category >= Categories())
        return;

    const SettingCategory cat = (SettingCategory)Category;
    if (cat == SettingCategory::Input)
    {
        Row map;
        map.IsSetting = false;
        map.IsMap = true;
        map.Name = T("Button layout");
        map.Value = T("Open");
        map.Help = T("The current buttons on the whole screen. Press a button to see what it does.");
        Rows.push_back(map);
    }
    if (cat == SettingCategory::Achievements)
    {
        Row a;
        a.IsSetting = false;
        a.IsAccount = true;
        a.Name = T("Account");
        const bool in = Account.Now == Achievements::Account::State::LoggedIn;
        const bool busy = Account.Now == Achievements::Account::State::LoggingIn;
        a.Value = in ? Account.Name : T(busy ? "Logging in\xE2\x80\xA6" : "Log in");
        if (!GameKeyName.empty())
        {
            if (in)
                a.Help = TF("Logged in as %s.", Account.Name.c_str());
            a.Disabled = T("This one applies to every game: change it in Settings in the main menu.");
        }
        else if (in)
            a.Help = TF("Logged in as %s.", Account.Name.c_str()) + "\n\n" +
                     (Account.Unsent ? TF("Not sent yet: %u. What you unlocked is kept on the SD card and is sent "
                                          "when there is a connection.",
                                          Account.Unsent) + "\n\n"
                                     : "") +
                     T("This console keeps a login of its own, not your password. Logging out removes it.");
        else
            a.Help = T("Achievements need an account at retroachievements.org, which is free. Make one "
                       "there first, then enter its user name and password here.\n\nThe password goes "
                       "to RetroAchievements only and is not kept.");
        Rows.push_back(a);
    }
    for (int i = 0; i < (int)SettingId::Count; i++)
    {
        const SettingDef& d = Setting((SettingId)i);
        if (d.Category != cat)
            continue;
        // How the pointer is, only when there is one.
        if ((d.Id == SettingId::PointerSpeed || d.Id == SettingId::PointerStyle || d.Id == SettingId::PointerSize) &&
            !Value(SettingId::StickPointer))
            continue;
        if (d.Id == SettingId::UserLanguage)
        {
            Row heading;
            heading.IsSetting = false;
            heading.IsHeading = true;
            heading.Name = T("DS user information");
            Rows.push_back(heading);
        }
        Row r;
        r.Id = d.Id;
        Rows.push_back(r);
        if (d.Id == SettingId::UserLanguage)
        {
            AddUserText(Config::UserTextId::Name);
            AddUserText(Config::UserTextId::Message);
        }
        // The GBA game's ROM under GBA slot, as on the in-game menu's GBA
        // slot page.
        if (d.Id == SettingId::GbaSlot && Value(SettingId::GbaSlot) == kGbaGame)
        {
            const std::string rom = Cfg.GbaRom(GameKeyName);
            Row g;
            g.IsSetting = false;
            g.IsGbaRom = true;
            g.Name = T("GBA game");
            g.Value = rom.empty() ? T("Choose a ROM") : FileNameOf(rom);
            g.Help = (rom.empty() ? std::string() : rom + "\n\n") + T(kGbaGameHelp);
            g.Disabled = DisabledReason(SettingId::GbaSlot);
            Rows.push_back(g);
        }
        // No "Fast memory" row: kaiHEN delivers no memory faults (SW2PS2's
        // probe), so the JIT always runs without it (removed 2026-11-27).
    }

    if (cat == SettingCategory::Input)
    {
        Row heading;
        heading.IsSetting = false;
        heading.IsHeading = true;
        heading.Name = T("Button mapping");
        Rows.push_back(heading);
        // The Guitar Grip's only for a game that has it.
        const bool grip = GripShown() != ButtonMap::Grip::Out;
        for (Bind b : BindingRows())
        {
            if (b >= Bind::GuitarGreen && b <= Bind::GuitarBlue && !grip)
                continue;
            if (b == Bind::PointerTouch && !Value(SettingId::StickPointer))
                continue;
            Row r;
            r.IsSetting = false;
            r.IsBind = true;
            r.BindId = b;
            Rows.push_back(r);
        }
    }

    if (cat == SettingCategory::Emulation)
    {
        const BiosStatus& st = Context.Bios;
        const bool dsi = Value(SettingId::Console) == kConsoleDSi;
        Row bios;
        bios.IsSetting = false;
        bios.Name = T("BIOS and firmware");
        bios.Value = (dsi ? st.DSiExternal() : st.DSExternal()) ? T("From files") : "FreeBIOS";
        auto found = [](bool f) { return T(f ? "found" : "missing"); };
        bios.Help = TF("Files in %s:", kDataDir) + "\n" +
                    TF("DS BIOS (bios9.bin, bios7.bin): %s", found(st.DSBios)) + "\n" +
                    TF("DS firmware (firmware.bin): %s", found(st.FirmwareSize != 0)) + "\n" +
                    TF("DSi BIOS (%s, %s): %s", st.DSiBios9File, st.DSiBios7File, found(st.DSiBios)) + "\n" +
                    TF("DSi firmware (%s): %s", st.DSiFirmwareFile, found(st.DSiFirmware)) + "\n" +
                    TF("DSi NAND (%s): %s", st.DSiNandFile, found(st.DSiNand)) + "\n" +
                    T("Without them the console uses the built-in FreeBIOS and a generated firmware, which "
                      "start games directly.");
        Rows.push_back(bios);
    }

    if (cat == SettingCategory::Achievements && GameKeyName.empty())
    {
        PlaceRows();
        return;
    }
    Row reset;
    reset.IsSetting = false;
    reset.IsReset = true;
    reset.Name = TF("Reset all %s settings", CategoryName(cat));
    const bool all = GameKeyName.empty();
    reset.Help = T(all ? "Puts every setting of this category back to its default."
                       : "Removes every value set for this game alone in this category. It then uses the settings of all "
                         "games.");
    if (!Cfg.CanReset(cat, GameKeyName))
        reset.Disabled = T(all ? "Everything here is at its default." : "This game has no values of its own here.");
    Rows.push_back(reset);
    PlaceRows();
}

void SettingsScreen::AddUserText(Config::UserTextId id)
{
    Row t;
    t.IsSetting = false;
    t.IsText = true;
    t.TextId = id;
    const std::string text = Cfg.UserText(id);
    t.Value = text.empty() ? T("Default") : text;
    if (id == Config::UserTextId::Name)
    {
        t.Name = T("User name");
        t.Help = T("The name a DS gives to its games, up to 10 characters. Some games greet you with it or show it to "
                   "other players. Letters a game has no picture of may be missing. Without one it is melonDS, or "
                   "the one in the firmware file; the file itself is not changed. Changes from the next game you "
                   "start.");
    }
    else
    {
        t.Name = T("Message");
        t.Help = T("The message of the DS's user, up to 26 characters. Few games show it. Changes from the next game "
                   "you start.");
    }
    if (!GameKeyName.empty())
        t.Disabled = T("This one applies to every game: change it in Settings in the main menu.");
    Rows.push_back(t);
}

void SettingsScreen::PlaceRows()
{
    float y = 0;
    for (Row& r : Rows)
    {
        if (r.IsReset)
            y += kResetGap;
        r.Y = y;
        r.H = r.IsHeading ? kHeadingH : kRowH;
        y += r.H + (kRowStep - kRowH);
    }
}

float SettingsScreen::RowsHeight() const
{
    return Rows.empty() ? 0 : Rows.back().Y + Rows.back().H;
}

void SettingsScreen::SetGbaRom(const std::string& path)
{
    Cfg.SetGbaRom(GameKeyName, path);
    BuildRows();
}

SettingsScreen::TextQuestion SettingsScreen::AskedText() const
{
    const Row& r = Rows[Selected];
    return {T(r.TextId == Config::UserTextId::Name ? "User name" : "Message"), Cfg.UserText(r.TextId),
            r.TextId == Config::UserTextId::Name ? kUserNameLength : kUserMessageLength};
}

void SettingsScreen::SetText(const std::string& text)
{
    if (Rows.empty() || !Rows[Selected].IsText)
        return;
    Cfg.SetUserText(Rows[Selected].TextId, text);
    BuildRows();
}

void SettingsScreen::SelectCategory(int index)
{
    Category = std::clamp(index, 0, CategoryCount() - 1);
    Touch.IgnoreTouch();
}

void SettingsScreen::EnterCategory(int index)
{
    Category = std::clamp(index, 0, Categories() - 1);
    Shown = Level::Category;
    PopupKind = Popup::None;
    BuildRows();
    Selected = 0;
    Scroll = ScrollTarget = 0;
}

void SettingsScreen::SelectRow(int index)
{
    if (Rows.empty())
    {
        Selected = 0;
        return;
    }
    index = std::clamp(index, 0, (int)Rows.size() - 1);
    if (Rows[index].IsHeading) // never the first or the last
        index += index < Selected ? -1 : 1;
    Selected = index;
    KeepRowVisible();
}

float SettingsScreen::MaxScroll() const
{
    return std::max(0.f, RowsHeight() - Layout().Rows.H);
}

void SettingsScreen::KeepRowVisible()
{
    const float view = Layout().Rows.H;
    if (Rows.empty())
        return;
    // With the heading above it, and the space above the last row.
    const int first = Selected > 0 && Rows[Selected - 1].IsHeading ? Selected - 1 : Selected;
    const float top = Rows[first].Y;
    const float bottom = Rows[Selected].Y + Rows[Selected].H;
    Touch.Stop();
    if (top < ScrollTarget)
        ScrollTarget = top;
    if (bottom > ScrollTarget + view)
        ScrollTarget = bottom - view;
    ScrollTarget = std::clamp(ScrollTarget, 0.f, MaxScroll());
}

float SettingsScreen::RowTop(int index) const
{
    return kRowsTop + (index < (int)Rows.size() ? Rows[index].Y : 0) - Scroll;
}

bool SettingsScreen::Changeable() const
{
    return !Rows.empty() && Rows[Selected].IsSetting && DisabledReason(Rows[Selected].Id).empty();
}

bool SettingsScreen::BindChangeable(Bind bind) const
{
    return GameKeyName.empty() || Config::BindPerGame(bind);
}

void SettingsScreen::SetBind(Bind bind, u64 buttons)
{
    if (GameKeyName.empty())
        Cfg.SetBind(bind, buttons);
    else
        Cfg.SetGameBind(bind, GameKeyName, buttons);
    BuildRows();
}

void SettingsScreen::AskReset()
{
    if (!Rows[Selected].Disabled.empty())
        return;
    Prompt = Question();
    PromptLogOut = false;
    Prompt.Open = true;
    Prompt.Title = Rows[Selected].Name;
    Prompt.Text = Rows[Selected].Help;
    Prompt.Confirm = T("Reset all");
}

void SettingsScreen::SetAccount(const Achievements::Account& account)
{
    if (account == Account)
        return;
    Account = account;
    if (Shown == Level::Category && (SettingCategory)Category == SettingCategory::Achievements)
        BuildRows(); // as many as before
}

SettingsScreen::Action SettingsScreen::ActivateAccount()
{
    if (!Rows[Selected].Disabled.empty())
        return Action::None;
    if (Account.Now == Achievements::Account::State::LoggedOut)
        return Action::LogIn;
    if (Account.Now == Achievements::Account::State::LoggedIn)
    {
        Prompt = Question();
        PromptLogOut = true;
        Prompt.Open = true;
        Prompt.Title = T("Log out?");
        Prompt.Text = T("Games then run without achievements. The ones you unlocked stay in your account.");
        Prompt.Confirm = T("Log out");
    }
    return Action::None;
}

int SettingsScreen::ChoiceCount(const SettingDef& d) const
{
    // Values only one game can have come last.
    int n = 0;
    while (n < (int)d.Values.size() && (!GameKeyName.empty() || Config::AllowedForAllGames(d.Id, n)))
        n++;
    return n;
}

std::string SettingsScreen::LabelOf(const SettingDef& d, int value, const std::string& game) const
{
    return d.Id == SettingId::GbaSlot ? GbaSlotLabel(value, game) : d.Label(value);
}

bool SettingsScreen::Change(int direction, bool wrap)
{
    if (Rows.empty() || !Rows[Selected].IsSetting)
        return false;
    const SettingId id = Rows[Selected].Id;
    if (!DisabledReason(id).empty())
        return false;

    const SettingDef& d = Setting(id);
    const int v = Value(id);
    int nv = v;
    switch (d.Type)
    {
    case SettingType::Toggle:
        nv = v ? 0 : 1;
        break;
    case SettingType::Choice:
    {
        const int n = ChoiceCount(d);
        nv = v + direction;
        nv = wrap ? (nv % n + n) % n : std::clamp(nv, 0, n - 1);
        break;
    }
    case SettingType::Number:
        nv = v + direction;
        if (wrap && nv > d.Max)
            nv = d.Min;
        nv = d.Clamp(nv);
        break;
    case SettingType::Date:
        break; // in its popup only
    }
    if (nv == v)
        return false;
    SetValue(id, nv);
    // Auto-rotate off: the picture stays the way it is turned now, as in the
    // in-game menu, not that of a position chosen some other time. A game's
    // own setting only when it, or auto-rotate for all games, turned what is
    // on the screen now.
    if (id == SettingId::AutoRotate && !nv &&
        (GameKeyName.empty() || Context.InGame || Cfg.Get(SettingId::AutoRotate)) &&
        Value(SettingId::SwitchPosition) != ChoiceOfTurns(Turn))
        SetValue(SettingId::SwitchPosition, ChoiceOfTurns(Turn));
    BuildRows();
    return true;
}

bool SettingsScreen::ResetSelected()
{
    if (!Rows.empty() && Rows[Selected].IsBind)
    {
        const Bind b = Rows[Selected].BindId;
        if (!GameKeyName.empty())
        {
            if (!Cfg.OverridesBind(b, GameKeyName))
                return false;
            Cfg.ClearGameBind(b, GameKeyName);
        }
        else if (Cfg.GetBind(b) == Binding(b).Default)
            return false;
        else
            Cfg.ResetBind(b);
        BuildRows();
        return true;
    }
    if (!Rows.empty() && Rows[Selected].IsText)
    {
        if (!GameKeyName.empty() || Cfg.UserText(Rows[Selected].TextId).empty())
            return false;
        SetText("");
        return true;
    }
    if (Rows.empty() || !Rows[Selected].IsSetting)
        return false;
    const SettingId id = Rows[Selected].Id;
    if (!DisabledReason(id).empty())
        return false;
    if (!GameKeyName.empty())
    {
        if (!Overridden(id))
            return false;
        Cfg.ClearGame(id, GameKeyName);
    }
    else
    {
        if (Cfg.Get(id) == Setting(id).Default)
            return false;
        Cfg.Reset(id);
    }
    BuildRows();
    return true;
}

bool SettingsScreen::Activate()
{
    if (!Changeable())
        return false;
    const SettingDef& d = Setting(Rows[Selected].Id);
    switch (d.Type)
    {
    case SettingType::Toggle:
        return Change(1, true);
    case SettingType::Choice:
        PopupKind = Popup::Choice;
        PopupValue = Value(d.Id);
        if (d.Id == SettingId::UserColor)
        {
            PopupKind = Popup::Palette;
            PopupValue = std::max(1, PopupValue);
        }
        KeepRowVisible();
        return false;
    case SettingType::Date:
        PopupKind = Popup::Date;
        PopupValue = Value(d.Id) ? Value(d.Id) : 101;
        PopupField = 0;
        KeepRowVisible();
        return false;
    case SettingType::Number:
        PopupKind = Popup::Number;
        PopupValue = Value(d.Id);
        KeepRowVisible();
        return false;
    }
    return false;
}

void SettingsScreen::ClosePopup(bool apply, Action& action)
{
    if (apply && Changeable())
    {
        const SettingId id = Rows[Selected].Id;
        const int v = Setting(id).Clamp(PopupValue);
        if (v != Value(id))
        {
            SetValue(id, v);
            BuildRows();
            action = Action::Changed;
        }
    }
    PopupKind = Popup::None;
    PopupBox = Box();
    for (int i = 0; i < 2; i++)
        MinusBox[i] = PlusBox[i] = NumberBox[i] = Box();
}

void SettingsScreen::StepDate(int direction)
{
    int month = PopupValue / 100, day = PopupValue % 100;
    if (PopupField == 0)
        month = (month + direction + 11) % 12 + 1;
    else
        day = (day + direction + DaysOfMonth(month) - 1) % DaysOfMonth(month) + 1;
    PopupValue = month * 100 + std::min(day, DaysOfMonth(month));
}

SettingsScreen::Action SettingsScreen::Update(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    // A click when a direction moves the cursor or the value in a popup, L
    // and R move to another category, or another button does something (an
    // action, or a change on screen); a tapped hint counts as its button.
    // Not while a binding is captured (the buttons are the binding), or for
    // other taps.
    if (Capture != CapturePhase::None)
        return UpdateInput(down, held, touching, touchX, touchY);
    const u64 pressed = down | PendingDown;
    const std::array<int, 9> before = MenuState();
    const Action action = UpdateInput(down, held, touching, touchX, touchY);
    const u64 moves = kUp | kDown | kLeft | kRight | HidNpadButton_L | HidNpadButton_R;
    const u64 buttons = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y | HidNpadButton_Plus |
                        HidNpadButton_Minus;
    const bool changed = MenuState() != before;
    if (pressed & buttons ? action != Action::None || changed : ((pressed | held) & moves) && changed)
        UiSound::Click();
    return action;
}

std::array<int, 9> SettingsScreen::MenuState() const
{
    return {(int)Shown, Category, Selected, (int)PopupKind, PopupValue, PopupField, (int)Capture, (int)Prompt.Open,
            Prompt.Choice};
}

SettingsScreen::Action SettingsScreen::UpdateInput(u64 down, u64 held, bool touching, float touchX, float touchY)
{
    if (Capture != CapturePhase::None)
        return UpdateCapture(held, touching, touchX, touchY);

    Action action = Action::None;
    Held = held & ~(u64)HidNpadButton_B; // B goes back
    down = TurnDirections(down, PadTurn) | PendingDown;
    held = TurnDirections(held, PadTurn);
    PendingDown = 0;

    HandleTouch(touching, touchX, touchY, action);
    if (down)
        Touch.Stop();
    if (action != Action::None || Capture != CapturePhase::None)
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
    {
        if (Prompt.Update(down, nav) != Question::Answer::Yes)
            return Action::None;
        if (PromptLogOut)
            return Action::LogOut;
        Cfg.Reset((SettingCategory)Category, GameKeyName);
        BuildRows();
        SelectRow((int)Rows.size() - 1); // where it was asked
        return Action::Changed;
    }
    if (PopupKind != Popup::None)
        return UpdatePopup(down, nav);
    if (Shown == Level::Home)
        return UpdateHome(down, nav);
    if (Shown == Level::Map)
    {
        // The other buttons light up on the picture while held.
        if (down & HidNpadButton_B)
            Shown = Level::Category;
        return Action::None;
    }
    return UpdateCategory(down, nav);
}

SettingsScreen::Action SettingsScreen::UpdateHome(u64 down, u64 nav)
{
    Action action = Action::None;
    const int count = CategoryCount();
    if (nav & kUp)
        Category = std::max(0, Category - 1);
    else if (nav & kDown)
        Category = std::min(count - 1, Category + 1);

    // Only A opens a category (not Right as well, 2026-11-27).
    if (down & HidNpadButton_A)
    {
        if (Category < Categories())
            EnterCategory(Category);
        else if (Cfg.HasGame(GameKeyName))
        {
            Cfg.ClearGame(GameKeyName);
            action = Action::Changed;
        }
    }
    else if (down & HidNpadButton_B)
    {
        action = Action::Close;
    }
    return action;
}

SettingsScreen::Action SettingsScreen::UpdateCategory(u64 down, u64 nav)
{
    Action action = Action::None;
    if (down & HidNpadButton_B)
    {
        Shown = Level::Home;
        return action;
    }

    // L and R step through the categories.
    if (down & (HidNpadButton_L | HidNpadButton_R))
    {
        const int next = std::clamp(Category + ((down & HidNpadButton_L) ? -1 : 1), 0, Categories() - 1);
        if (next != Category)
            EnterCategory(next);
        return action;
    }

    if (nav & kUp)
        SelectRow(Selected - 1);
    else if (nav & kDown)
        SelectRow(Selected + 1);

    if (!Rows.empty() && Rows[Selected].IsBind)
    {
        const Bind b = Rows[Selected].BindId;
        if (!BindChangeable(b))
            return action;
        if (down & HidNpadButton_A)
            StartCapture(b);
        else if ((down & HidNpadButton_X) && Config::BindClearable(b) && Cfg.GetBind(b, GameKeyName))
        {
            SetBind(b, 0);
            action = Action::Changed;
        }
        else if ((down & HidNpadButton_Y) && ResetSelected())
            action = Action::Changed;
        return action;
    }

    if (!Rows.empty() && Rows[Selected].IsMap)
    {
        if (down & HidNpadButton_A)
            Shown = Level::Map;
        return action;
    }

    if (!Rows.empty() && Rows[Selected].IsReset)
    {
        if (down & HidNpadButton_A)
            AskReset();
        return action;
    }

    if (!Rows.empty() && Rows[Selected].IsAccount)
    {
        if (down & HidNpadButton_A)
            action = ActivateAccount();
        return action;
    }

    if (!Rows.empty() && Rows[Selected].IsGbaRom)
    {
        if ((down & HidNpadButton_A) && Rows[Selected].Disabled.empty())
            action = Action::PickGbaRom;
        return action;
    }

    if (!Rows.empty() && Rows[Selected].IsText)
    {
        if ((down & HidNpadButton_A) && Rows[Selected].Disabled.empty())
            action = Action::TypeText;
        else if ((down & HidNpadButton_Y) && ResetSelected())
            action = Action::Changed;
        return action;
    }

    // A changes a setting (a toggle at once, a choice or a number in its
    // popup); Left and Right do not step through values (2026-11-27).
    bool changed = false;
    if (down & HidNpadButton_A)
        changed = Activate();
    else if (down & HidNpadButton_Y)
        changed = ResetSelected();
    if (changed)
        action = Action::Changed;
    return action;
}

SettingsScreen::Action SettingsScreen::UpdatePopup(u64 down, u64 nav)
{
    Action action = Action::None;
    if (!Changeable())
    {
        ClosePopup(false, action);
        return action;
    }
    const SettingDef& d = Setting(Rows[Selected].Id);
    if (PopupKind == Popup::Choice)
    {
        const int n = ChoiceCount(d);
        if (nav & kUp)
            PopupValue = std::max(0, PopupValue - 1);
        else if (nav & kDown)
            PopupValue = std::min(n - 1, PopupValue + 1);
    }
    else if (PopupKind == Popup::Palette)
    {
        const int step = (nav & kUp) ? -kPaletteColumns : (nav & kDown) ? kPaletteColumns : (nav & kLeft) ? -1
                         : (nav & kRight)                               ? 1
                                                                        : 0;
        if (PopupValue + step >= 1 && PopupValue + step <= kUserColors)
            PopupValue += step;
    }
    else if (PopupKind == Popup::Date)
    {
        if (nav & (kUp | kDown))
            PopupField = (nav & kUp) ? 0 : 1;
        else if (nav & (kLeft | kRight))
            StepDate((nav & kLeft) ? -1 : 1);
    }
    else
    {
        if (nav & (kLeft | kDown))
            PopupValue = d.Clamp(PopupValue - 1);
        else if (nav & (kRight | kUp))
            PopupValue = d.Clamp(PopupValue + 1);
    }

    if (down & HidNpadButton_A)
        ClosePopup(true, action);
    else if (down & HidNpadButton_B)
        ClosePopup(false, action);
    return action;
}

void SettingsScreen::HandleTouch(bool touching, float x, float y, Action& action)
{
    TouchScroll::Area list = {};
    if (Shown == Level::Category && PopupKind == Popup::None && !Prompt.Open)
    {
        const Box rows = Layout().Rows;
        list = {rows.X, rows.Y, rows.W, rows.H};
    }
    if (Touch.Update(touching, x, y, list, &Scroll, &ScrollTarget, MaxScroll()))
        Tap(Touch.StartX, Touch.StartY, action);
}

void SettingsScreen::Tap(float x, float y, Action& action)
{
    // The button hints are the buttons.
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

    if (PopupKind != Popup::None)
    {
        TapPopup(x, y, action);
        return;
    }

    if (BackBox.Contains(x, y))
    {
        if (Shown == Level::Map)
            Shown = Level::Category;
        else if (Shown == Level::Category)
            Shown = Level::Home;
        else
            action = Action::Close;
        return;
    }
    if (Shown == Level::Map)
        return;

    const Shape g = Layout();
    if (Shown == Level::Home)
    {
        const CardLayout cards = Cards(CategoryCount(), g.ListBottom);
        const int index = (int)floorf((y - kCardsTop) / cards.Step);
        if (x < kCardX || x >= kCardX + g.CardW || index < 0 || index >= CategoryCount() ||
            y - kCardsTop - index * cards.Step >= cards.H)
            return;
        Category = index;
        if (index < Categories())
            EnterCategory(index);
        else if (Cfg.HasGame(GameKeyName))
        {
            Cfg.ClearGame(GameKeyName);
            action = Action::Changed;
        }
        return;
    }

    if (g.Rows.Contains(x, y))
    {
        const float offset = y - kRowsTop + Scroll;
        int index = 0;
        while (index < (int)Rows.size() && offset >= Rows[index].Y + Rows[index].H)
            index++;
        if (index >= (int)Rows.size() || offset < Rows[index].Y || Rows[index].IsHeading)
            return;
        if (index != Selected)
        {
            SelectRow(index);
            return;
        }
        // The selected row again: as A.
        if (Rows[index].IsBind)
        {
            if (BindChangeable(Rows[index].BindId))
                StartCapture(Rows[index].BindId);
        }
        else if (Rows[index].IsMap)
            Shown = Level::Map;
        else if (Rows[index].IsReset)
            AskReset();
        else if (Rows[index].IsAccount)
            action = ActivateAccount();
        else if (Rows[index].IsGbaRom)
        {
            if (Rows[index].Disabled.empty())
                action = Action::PickGbaRom;
        }
        else if (Rows[index].IsText)
        {
            if (Rows[index].Disabled.empty())
                action = Action::TypeText;
        }
        else if (Activate())
            action = Action::Changed;
    }
}

void SettingsScreen::TapPopup(float x, float y, Action& action)
{
    if (PopupKind == Popup::Choice)
    {
        if (PopupBox.Contains(x, y))
        {
            const int index = (int)floorf((y - PopupItemsTop) / kItemH);
            if (index >= 0 && Changeable() && index < ChoiceCount(Setting(Rows[Selected].Id)))
            {
                PopupValue = index;
                ClosePopup(true, action);
            }
            return;
        }
        ClosePopup(false, action); // outside: as B
        return;
    }
    if (PopupKind == Popup::Palette)
    {
        if (!PopupBox.Contains(x, y))
        {
            ClosePopup(false, action);
            return;
        }
        const int column = (int)floorf((x - PopupBox.X - kPopupPad) / kPaletteCell);
        const int line = (int)floorf((y - PopupItemsTop) / kPaletteCell);
        if (column >= 0 && column < kPaletteColumns && line >= 0 && line < kUserColors / kPaletteColumns)
        {
            PopupValue = 1 + line * kPaletteColumns + column;
            ClosePopup(true, action);
        }
        return;
    }

    if (Changeable())
    {
        const SettingDef& d = Setting(Rows[Selected].Id);
        for (int i = 0; i < 2; i++)
        {
            const int step = MinusBox[i].Contains(x, y) ? -1 : PlusBox[i].Contains(x, y) ? 1 : 0;
            if (step && PopupKind == Popup::Date)
            {
                PopupField = i;
                StepDate(step);
                return;
            }
            if (step)
            {
                PopupValue = d.Clamp(PopupValue + step);
                return;
            }
            if (NumberBox[i].Contains(x, y))
            {
                ClosePopup(true, action);
                return;
            }
        }
        if (PopupBox.Contains(x, y))
            return;
    }
    ClosePopup(false, action);
}

void SettingsScreen::StartCapture(Bind bind)
{
    Capture = CapturePhase::WaitRelease;
    CaptureBind = bind;
    CaptureMask = 0;
    CaptureStartMS = TimeMS();
}

SettingsScreen::Action SettingsScreen::UpdateCapture(u64 held, bool touching, float x, float y)
{
    // Touch: Cancel (on release, as everywhere).
    if (Touch.Update(touching, x, y) &&
        TouchScroll::Area{CancelX, CancelY, CancelW, CancelH}.Contains(Touch.StartX, Touch.StartY))
    {
        Capture = CapturePhase::None;
        return Action::None;
    }

    held &= Button::All;
    const u64 now = TimeMS();
    switch (Capture)
    {
    case CapturePhase::WaitRelease:
        if (!held)
        {
            Capture = CapturePhase::Listen;
            CaptureStartMS = now;
        }
        break;
    case CapturePhase::Listen:
        if (held)
        {
            Capture = CapturePhase::Hold;
            CaptureMask = held;
        }
        else if (now - CaptureStartMS > kCaptureTimeoutMS)
        {
            Capture = CapturePhase::None;
        }
        break;
    case CapturePhase::Hold:
        CaptureMask |= held;
        if (!held)
        {
            Capture = CapturePhase::None;
            SetBind(CaptureBind, CaptureMask);
            RepeatFrames = 0;
            return Action::Changed;
        }
        break;
    default:
        break;
    }
    return Action::None;
}

std::string SettingsScreen::BindHelp(Bind bind) const
{
    const BindDef& d = Binding(bind);
    std::string help;
    if (d.Hotkey)
    {
        help = T(d.Help);
        if (GameKeyName.empty()) // in a game, its value and that of all games are below
            help += std::string("\n") +
                    T("If you set several buttons, hold all of them together. They do not reach the DS while the "
                      "hotkey works.");
    }
    // Only in some games: the picture leaves them out in the others.
    else if (bind >= Bind::GuitarGreen && bind <= Bind::GuitarBlue)
        help = T(Binding(Bind::GuitarGreen).Help);
    else
        help = TF("The Switch button for %s. You can set several buttons: any one of them works.", T(d.Name));
    return help; // what else uses the buttons is on the picture (DrawButtons)
}

void SettingsScreen::DrawCapture(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const BindDef& d = Binding(CaptureBind);
    ui.Rect(0, 0, ui.Width(), ui.Height(), 0x99000000);

    const float w = 600, h = 300, x = (ui.Width() - w) / 2, y = (ui.Height() - h) / 2;
    ui.Rect(x, y, w, h, c.Panel, 20);
    const std::string title = d.Hotkey ? TF("Press the buttons for %s", T(d.Name)) : TF("Press the button for %s", T(d.Name));
    Font.Draw(ui, x + 32, y + 28, title.c_str(), 22, c.Ink, FontWeight::Medium, w - 64);
    // Two lines fit above the buttons shown (translations run longer).
    Font.DrawWrapped(ui, x + 32, y + 62, w - 64,
                     T(d.Hotkey ? "Hold them together, then let go." : "One button, or several at once; then let go."),
                     16, c.Dim);

    const char* waiting = T(Capture == CapturePhase::WaitRelease ? "Let go of the buttons first\xE2\x80\xA6" : "Waiting\xE2\x80\xA6");
    const std::string shown = Capture == CapturePhase::Hold ? ButtonsLabel(CaptureMask, d.Hotkey) : waiting;
    const float sw = Font.Measure(shown.c_str(), 26, FontWeight::Medium);
    Font.Draw(ui, x + (w - sw) / 2, y + 116, shown.c_str(), 26,
              Capture == CapturePhase::Hold ? c.Accent : c.Faint, FontWeight::Medium);

    // Time left before it gives up.
    if (Capture == CapturePhase::Listen)
    {
        const u64 elapsed = std::min<u64>(TimeMS() - CaptureStartMS, kCaptureTimeoutMS);
        const float frac = 1.f - (float)elapsed / kCaptureTimeoutMS;
        ui.Rect(x + 32, y + 178, w - 64, 6, c.Line, 3);
        ui.Rect(x + 32, y + 178, (w - 64) * frac, 6, c.Accent, 3);
    }

    const std::string now = TF("Now: %s", ButtonsLabel(Cfg.GetBind(CaptureBind, GameKeyName), d.Hotkey).c_str());
    Font.Draw(ui, x + 32, y + 204, now.c_str(), 15, c.Dim, FontWeight::Regular, w - 64 - 140);

    // Cancel, by touch (every button can be bound).
    const char* cancel = T("Cancel");
    const float cw = Font.Measure(cancel, 17, FontWeight::Medium);
    const float bw = std::max(120.f, cw + 40), bh = 44;
    CancelX = x + w - 32 - bw;
    CancelY = y + h - 28 - bh;
    CancelW = bw;
    CancelH = bh;
    ui.Rect(CancelX, CancelY, bw, bh, c.Chip, bh / 2);
    Font.Draw(ui, CancelX + (bw - cw) / 2, CancelY + 11, cancel, 17, c.ChipInk, FontWeight::Medium);
    Font.Draw(ui, x + 32, y + h - 28 - 34, T("Touch Cancel, or wait 10 s."), 14, c.Faint, FontWeight::Regular, w - 64 - bw - 16);
}

// ---------------------------------------------------------------- drawing

void SettingsScreen::Render(UiRender& ui)
{
    if (Shown != Level::Home && UiLanguage() != RowsLanguage)
        BuildRows(); // Language was changed here
    Font.SetScale(ui.Scale());
    Touch.Step(Scroll, ScrollTarget, MaxScroll());

    const Palette& c = Theme::Colors();
    ui.Rect(0, 0, ui.Width(), ui.Height(), c.Ground);
    if (Shown == Level::Map)
    {
        DrawHeader(ui);
        ButtonMap::DrawLarge(ui, Font, ButtonsShown(), GripShown(), Cfg.Effective(GameKeyName),
                             Held, kHeaderH + 8, Layout().Footer.Y - 14);
        DrawFooter(ui);
        return;
    }
    if (Shown == Level::Home)
        DrawHome(ui);
    else
        DrawRows(ui);
    DrawHeader(ui);
    DrawHelp(ui);
    DrawFooter(ui);
    if (PopupKind != Popup::None)
        DrawPopup(ui);
    DrawPreview(ui); // over the pop-up's dimming
    DrawButtons(ui);
    DrawGripNote(ui);
    if (Capture != CapturePhase::None)
        DrawCapture(ui);
    if (Prompt.Open)
        Prompt.Render(ui, Font);
}

void SettingsScreen::DrawHeader(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const float w = Layout().ListW;
    ui.Rect(0, 0, w, kHeaderH, c.Ground);
    const std::string scope = GameKeyName.empty() ? T("All games") : GameTitle;
    const u32 scopeInk = GameKeyName.empty() ? c.Dim : c.Accent;
    if (Shown == Level::Home)
    {
        // The logo, "Settings", and whose settings these are.
        if (ui.Logo().Id)
            ui.Image(ui.Logo(), 30, 18, 48, 48);
        Font.Draw(ui, 90, 18, T("Settings"), 26, c.Ink, FontWeight::Medium);
        Font.Draw(ui, 90, 54, scope.c_str(), 15, scopeInk, FontWeight::Regular, w - 90 - 24);
    }
    else
    {
        // The way back to the list, and where this is.
        Font.Draw(ui, 28, 22, kChevronLeft, 34, c.Accent, FontWeight::Medium);
        const bool map = Shown == Level::Map;
        const std::string dot = "  \xC2\xB7  ";
        const std::string where = T("Settings") + dot + scope + (map ? dot + CategoryName(SettingCategory::Input) : "");
        Font.Draw(ui, 58, 16, where.c_str(), 15, scopeInk, FontWeight::Regular, w - 58 - 24);
        Font.Draw(ui, 58, 38, map ? T("Button layout") : CategoryName((SettingCategory)Category), 24, c.Ink, FontWeight::Medium);
    }
    BackBox = {0, 0, 420, kHeaderH - 8};
}

void SettingsScreen::DrawHome(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const CardLayout cards = Cards(CategoryCount(), g.ListBottom);
    for (int i = 0; i < CategoryCount(); i++)
    {
        const float y = kCardsTop + i * cards.Step;
        const bool focused = i == Category;
        const bool clear = i >= Categories(); // "use all-game settings"
        if (clear)
            ui.Rect(kCardX + 12, y - (cards.Step - cards.H) / 2 - 1, g.CardW - 24, 1, c.Line);

        const char* name = clear ? T("Use all-game settings") : CategoryName((SettingCategory)i);
        const char* help = clear ? T("Removes every value set for this game alone.")
                                 : CategoryHelp((SettingCategory)i);
        u32 ink = c.Ink;
        if (clear)
            ink = Cfg.HasGame(GameKeyName) ? c.Warn : c.Faint;
        DrawSettingsCard(ui, Font, kCardX, y, g.CardW, cards.H, name, help, ink, clear ? c.Faint : c.Dim, focused);
    }
}

void DrawSettingsCard(UiRender& ui, UiFont& font, float x, float y, float w, float h, const char* name,
                      const char* help, u32 ink, u32 helpInk, bool focused)
{
    const Palette& c = Theme::Colors();
    ui.Rect(x, y, w, h, focused ? c.Selection : c.Panel, 14);
    if (focused)
    {
        ui.Outline(x - 3, y - 3, w + 6, h + 6, c.Accent, 17, 3);
        // An accent bar marks it too.
        ui.Rect(x + 12, y + 14, 4, h - 28, c.Accent, 2);
    }
    font.Draw(ui, x + 30, y + 10, name, 20, ink, FontWeight::Medium, w - 2 * 30);
    font.Draw(ui, x + 30, y + 38, help, 15, helpInk, FontWeight::Regular, w - 2 * 30);
}

void SettingsScreen::DrawRows(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const BindValues binds = Cfg.EffectiveBinds(GameKeyName);
    const Shape g = Layout();
    ui.PushClip(g.Rows.X, kRowsTop - 6, g.Rows.W, g.Rows.H + 12);
    for (int i = 0; i < (int)Rows.size(); i++)
    {
        const float y = RowTop(i);
        if (y + kRowH < kRowsTop - 6)
            continue;
        if (y > g.ListBottom)
            break;
        const Row& r = Rows[i];
        if (r.IsHeading)
        {
            // Its name low, close to its rows, and a line beside it.
            const float textY = y + kHeadingH - 26;
            Font.Draw(ui, g.RowX + 8, textY, r.Name.c_str(), 16, c.Dim, FontWeight::Medium);
            const float lineX = g.RowX + 8 + Font.Measure(r.Name.c_str(), 16, FontWeight::Medium) + 16;
            ui.Rect(lineX, textY + 11, g.RowX + g.RowW - lineX, 1, c.Line);
            continue;
        }
        if (r.IsReset)
            ui.Rect(g.RowX + 8, y - (kResetGap + kRowStep - kRowH) / 2, g.RowW - 8, 1, c.Line);
        const bool selected = i == Selected;
        if (selected)
        {
            ui.Rect(g.RowX, y, g.RowW, kRowH, c.Selection, 12);
            ui.Outline(g.RowX - 3, y - 3, g.RowW + 6, kRowH + 6, c.Accent, 15, 3);
        }

        std::string name, value;
        bool disabled, own = false;
        SettingType type = SettingType::Choice;
        int raw = 0;
        if (r.IsSetting)
        {
            const SettingDef& d = Setting(r.Id);
            name = T(d.Name);
            raw = Value(r.Id);
            value = LabelOf(d, raw, GameKeyName);
            disabled = !DisabledReason(r.Id).empty();
            if (r.Id == SettingId::SwitchPosition && Value(SettingId::AutoRotate))
                value = T("Auto");
            own = Overridden(r.Id);
            type = d.Type;
        }
        else if (r.IsBind)
        {
            const BindDef& b = Binding(r.BindId);
            name = T(b.Name);
            value = ButtonsLabel(binds[(size_t)r.BindId], b.Hotkey);
            disabled = !BindChangeable(r.BindId);
            own = Cfg.OverridesBind(r.BindId, GameKeyName);
        }
        else
        {
            name = r.Name;
            value = r.Value;
            disabled = !r.Disabled.empty();
            // The GBA ROM is this game's own with its own GBA slot.
            own = r.IsGbaRom && Overridden(SettingId::GbaSlot);
        }

        // This game's own values have a dot; values it takes from all
        // games are dimmer.
        if (own)
            ui.Rect(g.RowX + 9, y + kRowH / 2 - 3, 6, 6, c.Accent, 3);
        const bool choosable = r.IsSetting || r.IsGbaRom || r.IsText; // a value the row changes
        const bool inherited = !GameKeyName.empty() && (choosable || r.IsBind) && !own;
        const u32 ink = disabled ? c.Faint : r.IsReset ? c.Warn : c.Ink;
        u32 valueInk = disabled ? c.Faint : (inherited ? c.Dim : c.Accent);
        if (r.IsGbaRom && !disabled && Cfg.GbaRom(GameKeyName).empty())
            valueInk = c.Warn;
        else if (r.IsAccount && !disabled)
            valueInk = Account.Now == Achievements::Account::State::LoggingIn ? c.Dim : c.Accent;
        else if (!choosable && !r.IsBind && !r.IsMap && !disabled)
            valueInk = c.Dim;

        float valueLeft;
        if (r.IsSetting && type == SettingType::Toggle)
        {
            const float pw = 50, ph = 28, px = g.ValueRight - pw, py = y + (kRowH - ph) / 2;
            const u32 track = raw ? (disabled ? c.Faint : (inherited ? c.Dim : c.Accent)) : c.Line;
            ui.Rect(px, py, pw, ph, track, ph / 2);
            ui.Rect(raw ? px + pw - ph + 3 : px + 3, py + 3, ph - 6, ph - 6, raw ? c.AccentInk : c.Ground, (ph - 6) / 2);
            valueLeft = px;
        }
        else
        {
            // A choice shows a caret (A opens its list); a choice or a
            // number that can change sits in a box when selected.
            const bool caret = ((r.IsSetting && type == SettingType::Choice) || r.IsGbaRom) && !disabled;
            // At most half the row, so that a long value (a translation)
            // leaves the name room.
            const float maxW = (g.ValueRight - g.RowX) * 0.5f;
            // The favorite color itself.
            const bool swatch = r.IsSetting && r.Id == SettingId::UserColor && raw > 0;
            const float vw = swatch ? 40 : std::min(maxW, Font.Measure(value.c_str(), 17, FontWeight::Medium));
            float x = g.ValueRight - (caret ? 18 : 0) - vw;
            if (selected && choosable && !disabled)
                ui.Outline(x - 12, y + 10, g.ValueRight - x + 24, kRowH - 20, c.Accent, 10, 1.5f);
            if (swatch)
            {
                ui.Rect(x, y + kRowH / 2 - 12, vw, 24, kUserColor[raw - 1], 7);
                ui.Outline(x, y + kRowH / 2 - 12, vw, 24, c.Line, 7, 1);
            }
            else
                Font.Draw(ui, x, y + 17, value.c_str(), 17, valueInk, FontWeight::Medium, maxW);
            if (caret)
                DrawCaret(ui, g.ValueRight - 10, y + kRowH / 2 - 2, valueInk);
            valueLeft = x - (selected ? 12 : 0);
        }
        Font.Draw(ui, g.RowX + 24, y + 17, name.c_str(), 18, ink, FontWeight::Regular,
                  std::max(40.f, valueLeft - g.RowX - 24 - 16));
    }
    ui.PopClip();

    // Scroll position.
    const float view = g.Rows.H;
    const float content = RowsHeight();
    if (content > view)
    {
        const float barH = std::max(40.f, view * view / content);
        const float barY = kRowsTop + (view - barH) * (Scroll / (content - view));
        ui.Rect(g.Rows.X + g.Rows.W - 8, kRowsTop, 4, view, c.Line, 2);
        ui.Rect(g.Rows.X + g.Rows.W - 8, barY, 4, barH, c.Faint, 2);
    }
}

void DrawCategoryContents(UiRender& ui, UiFont& font, SettingCategory category, float x, float titleY, float textY,
                          float w, int columns, float bottom, const char* note)
{
    const Palette& c = Theme::Colors();
    font.Draw(ui, x, titleY, CategoryName(category), 22, c.Ink, FontWeight::Medium, w);
    float y = font.DrawWrapped(ui, x, textY, w, CategoryHelp(category), 16, c.Dim);
    if (note)
        y = font.DrawWrapped(ui, x, y + 12, w, note, 16, c.Dim);
    y += 24;
    font.Draw(ui, x, y, T("In this category"), 15, c.Faint, FontWeight::Medium, w);
    y += 30;
    std::vector<const char*> names;
    if (category == SettingCategory::Achievements)
        names.push_back(T("Account"));
    for (int i = 0; i < (int)SettingId::Count; i++)
    {
        if (Setting((SettingId)i).Category != category)
            continue;
        names.push_back(T(Setting((SettingId)i).Name));
        if (i == (int)SettingId::UserLanguage)
        {
            names.push_back(T("User name"));
            names.push_back(T("Message"));
        }
    }
    if (category == SettingCategory::Input)
        names.push_back(T("Button mapping"));
    // One column after the other, closer together where they would not fit.
    const int lines = ((int)names.size() + columns - 1) / columns;
    const float columnW = w / columns;
    const float step = lines > 1 ? std::clamp(std::floor((bottom - y) / (lines - 1)), 20.0f, 28.0f) : 28;
    for (int i = 0; i < (int)names.size(); i++)
    {
        const float ix = x + i / lines * columnW, iy = y + i % lines * step;
        if (iy > bottom)
            continue;
        ui.Rect(ix + 2, iy + 9, 5, 5, c.Faint, 2.5f);
        font.Draw(ui, ix + 18, iy, names[i], 16, c.Ink, FontWeight::Regular, columnW - 18 - (columns > 1 ? 16 : 0));
    }
}

void SettingsScreen::DrawHelp(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(g.Help.X, g.Help.Y, g.Help.W, g.Help.H, c.Panel);
    const float x = g.Help.X + kHelpMargin, w = g.Help.W - 2 * kHelpMargin;

    if (Shown == Level::Home)
    {
        if (Category >= Categories())
        {
            Font.Draw(ui, x, g.TitleY, T("Use all-game settings"), 22, c.Ink, FontWeight::Medium, w);
            Font.DrawWrapped(ui, x, g.TextY, w,
                             Cfg.HasGame(GameKeyName)
                                 ? T("Press A to drop the values you set for this game. It then uses the "
                                     "settings of all games again.")
                                 : T("This game has no settings of its own: it uses those of all games."),
                             16, c.Dim);
            return;
        }
        // What the category holds; in portrait in two columns.
        DrawCategoryContents(ui, Font, (SettingCategory)Category, x, g.TitleY, g.TextY, w, g.Tall ? 2 : 1,
                             g.Footer.Y - 40,
                             GameKeyName.empty() ? nullptr
                                                 : T("What you change here applies to this game only; the other games "
                                                     "keep the settings of all games. Dots mark this game's own "
                                                     "values."));
        return;
    }

    if (Rows.empty())
        return;
    const Row& r = Rows[Selected];
    std::string title, help, disabled;
    if (r.IsSetting)
    {
        const SettingDef& d = Setting(r.Id);
        title = T(d.Name);
        help = T(d.Help);
        disabled = DisabledReason(r.Id);
    }
    else if (r.IsBind)
    {
        title = T(Binding(r.BindId).Name);
        help = BindHelp(r.BindId);
        if (!BindChangeable(r.BindId))
            disabled = T("This one applies to every game: change it in Settings in the main menu.");
    }
    else
    {
        title = r.Name;
        help = r.Help;
        disabled = r.IsAccount && r.Disabled.empty() ? Account.Problem : r.Disabled;
    }

    // "Reset all RetroAchievements settings" is longer than the panel in some
    // languages.
    const float titleSize = Font.Measure(title.c_str(), 22, FontWeight::Medium) > w ? 20 : 22;
    Font.Draw(ui, x, g.TitleY, title.c_str(), titleSize, c.Ink, FontWeight::Medium, w);
    float y = Font.DrawWrapped(ui, x, g.TextY, w, help.c_str(), 16, c.Dim);
    if (r.IsSetting && r.Id == SettingId::GbaSlot && GameKeyName.empty())
        y = Font.DrawWrapped(ui, x, y + 12, w,
                             T("The kind of pak cannot be set for all games. Choose it in a game's own settings, or "
                               "in the in-game menu under GBA slot."), 16, c.Ink);
    if (!disabled.empty())
        y = Font.DrawWrapped(ui, x, y + 12, w, disabled.c_str(), 16, c.Warn);
    else if (Context.InGame && (r.IsSetting ? AppliesAtNextStart(r.Id) : r.IsGbaRom || r.IsText))
        y = Font.DrawWrapped(ui, x, y + 12, w,
                             T("The game is running: this takes effect the next time it starts."), 16, c.Warn);
    else if (Context.InGame && r.IsReset && SomeApplyAtNextStart((SettingCategory)Category))
        y = Font.DrawWrapped(ui, x, y + 12, w,
                             T("The game is running: some of these take effect the next time it starts."), 16, c.Warn);

    if (!GameKeyName.empty() && (r.IsSetting ? Setting(r.Id).PerGame : r.IsBind && BindChangeable(r.BindId)))
    {
        std::string all, here;
        bool own;
        if (r.IsSetting)
        {
            const SettingDef& d = Setting(r.Id);
            own = Overridden(r.Id);
            all = LabelOf(d, Cfg.Get(r.Id), "");
            here = LabelOf(d, Value(r.Id), GameKeyName);
        }
        else
        {
            const bool together = Binding(r.BindId).Hotkey;
            own = Cfg.OverridesBind(r.BindId, GameKeyName);
            all = ButtonsLabel(Cfg.GetBind(r.BindId), together);
            here = ButtonsLabel(Cfg.GetBind(r.BindId, GameKeyName), together);
        }
        y += 20;
        const float column = Font.ColumnAfter({T("All games"), T("This game")}, 16, 120);
        Font.Draw(ui, x, y, T("All games"), 16, c.Dim);
        Font.Draw(ui, x + column, y, all.c_str(), 16, c.Ink, FontWeight::Regular, w - column);
        y += 30;
        Font.Draw(ui, x, y, T("This game"), 16, c.Dim);
        Font.Draw(ui, x + column, y, own ? here.c_str() : T("Same as all games"), 16, own ? c.Accent : c.Ink,
                  FontWeight::Regular, w - column);
        y += 24;
    }
    HelpBottom = y;
}

void SettingsScreen::DrawPreview(UiRender& ui)
{
    if (Shown != Level::Category || Rows.empty() || !Rows[Selected].IsSetting || !InPreview(Rows[Selected].Id))
        return;

    // In the list of a choice, what the highlighted value would give.
    SettingValues values = Cfg.Effective(GameKeyName);
    if (PopupKind == Popup::Choice)
        values[(size_t)Rows[Selected].Id] = PopupValue;

    const Palette& c = Theme::Colors();
    const Box box = Layout().Preview;
    ui.Rect(box.X, box.Y, box.W, box.H, c.Ground, 14);

    // With Auto-rotate both ways to hold the Switch, else the one chosen.
    struct Held
    {
        int Turn;
        std::string Caption;
    };
    std::vector<Held> held;
    if (values[(size_t)SettingId::AutoRotate])
        held = {{QuarterTurns(kPositionLandscape), T("Landscape")}, {QuarterTurns(kPositionLeftUp), T("Portrait")}};
    else
    {
        const int position = values[(size_t)SettingId::SwitchPosition];
        held = {{QuarterTurns(position), Setting(SettingId::SwitchPosition).Label(position)}};
    }

    constexpr float kEdge = 4, kGap = 24, kCaptionH = 24, kNoteH = 20;
    const bool both = held.size() > 1;
    // The long side of the Switch's screen, as large as there is room for.
    const float length = both ? 216 : held[0].Turn & 1 ? 200 : 336;
    const float breadth = length * 9 / 16;
    const float grip = length * 0.085f; // a Joy-Con
    const float totalL = length + 2 * (kEdge + grip), totalB = breadth + 2 * kEdge;

    float row = kGap * (held.size() - 1);
    for (const Held& h : held)
        row += h.Turn & 1 ? totalB : totalL;
    float left = box.X + (box.W - row) / 2;
    const int surfaceW = (int)lroundf(UiRender::kWidth * ui.Scale());
    const int surfaceH = (int)lroundf(UiRender::kHeight * ui.Scale());
    bool depends = false; // Auto sizing: the game would change the picture
    // Where to say so: under the landscape picture, where portrait next to
    // it leaves room, or else at the bottom.
    float noteX = box.X + box.W / 2, noteY = box.Y + box.H - kNoteH - 4, noteW = box.W - 24;

    for (const Held& h : held)
    {
        const bool tall = h.Turn & 1;
        const float w = tall ? totalB : totalL, hh = tall ? totalL : totalB;
        const float top = box.Y + (box.H - (both ? 0 : kNoteH) - hh - kCaptionH) / 2;
        if (both && !tall)
        {
            noteX = left + w / 2;
            noteY = top + hh + kCaptionH + 10;
            noteW = w;
        }

        // The console, from its own top left as held in landscape.
        auto part = [&](float x, float y, float pw, float ph, u32 color, float radius) {
            switch (h.Turn & 3)
            {
            case 1: ui.Rect(left + y, top + totalL - x - pw, ph, pw, color, radius); break;
            case 2: ui.Rect(left + totalL - x - pw, top + totalB - y - ph, pw, ph, color, radius); break;
            case 3: ui.Rect(left + totalB - y - ph, top + x, ph, pw, color, radius); break;
            default: ui.Rect(left + x, top + y, pw, ph, color, radius); break;
            }
        };
        const float stick = grip * 0.5f;
        part(0, 0, totalL, totalB, c.Line, 10);
        part((grip - stick) / 2, totalB * 0.2f, stick, stick, c.Faint, stick / 2);
        part(totalL - (grip + stick) / 2, totalB * 0.55f, stick, stick, c.Faint, stick / 2);
        part(grip - 2, 0, 3, totalB, Theme::kIconBlue, 0);
        part(totalL - grip - 1, 0, 3, totalB, Theme::kIconRed, 0);
        part(grip + 1, 0, length + 2 * kEdge - 2, totalB, 0xFF302C2D, 0);
        part(grip + kEdge, kEdge, length, breadth, 0xFF000000, 0);

        // The DS screens, upright for the player.
        const DisplaySettings display = DisplayFrom(values, h.Turn);
        const View view = {h.Turn, surfaceW, surfaceH};
        const std::vector<PlacedScreen> screens = PlaceScreens(display, view, screenSizing_EmphTop);
        depends |= display.Sizing == screenSizing_Auto && screens != PlaceScreens(display, view, screenSizing_Even);
        const float scale = length / surfaceW;
        const float x0 = left + (tall ? kEdge : grip + kEdge), y0 = top + (tall ? grip + kEdge : kEdge);
        for (const PlacedScreen& s : screens)
        {
            const float x = x0 + s.X * scale, y = y0 + s.Y * scale, sw = s.W * scale, sh = s.H * scale;
            ui.Rect(x, y, sw, sh, s.Bottom ? Theme::kIconBlue : Theme::kIconRed);
            ui.Outline(x, y, sw, sh, 0x80000000, 0, 1);
            // The name stands as the DS's picture does (Game rotation).
            const char* name = s.Bottom ? T("Bottom") : T("Top");
            const bool sideways = display.Rotation & 1;
            const float along = sideways ? sh : sw, across = sideways ? sw : sh;
            const float cx = x + sw / 2, cy = y + sh / 2;
            for (const float size : {17.f, 15.f, 13.f, 11.f}) // the largest one that fits, if any
            {
                const float nw = Font.Measure(name, size, FontWeight::Medium);
                if (nw + 4 > along || size + 5 > across)
                    continue;
                ui.SetTurn(display.Rotation, cx, cy);
                Font.Draw(ui, cx - nw / 2, cy - size * 0.7f, name, size, 0xFFFFFFFF, FontWeight::Medium);
                ui.SetTurn(0);
                break;
            }
        }

        const float cw = std::min(box.W - 24, Font.Measure(h.Caption.c_str(), 15));
        Font.Draw(ui, left + (w - cw) / 2, top + hh + 5, h.Caption.c_str(), 15, c.Dim, FontWeight::Regular,
                  box.W - 24);
        left += w + kGap;
    }

    if (depends)
    {
        // In the middle; on two lines, broken at the space nearest to the
        // half, where it is too long for one.
        std::string note = T("Auto: here with the main picture on the top screen"), rest;
        if (Font.Measure(note.c_str(), 13) > noteW)
        {
            const size_t half = note.size() / 2, before = note.rfind(' ', half), after = note.find(' ', half);
            const size_t at = after == std::string::npos || (before != std::string::npos && half - before < after - half)
                                  ? before : after;
            if (at != std::string::npos)
            {
                rest = note.substr(at + 1);
                note.resize(at);
            }
        }
        for (const std::string& line : {note, rest})
        {
            const float nw = std::min(noteW, Font.Measure(line.c_str(), 13));
            Font.Draw(ui, noteX - nw / 2, noteY, line.c_str(), 13, c.Dim, FontWeight::Regular, noteW);
            noteY += 18;
        }
    }
}

void SettingsScreen::DrawPopup(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    if (!Changeable())
        return;
    const SettingDef& d = Setting(Rows[Selected].Id);
    const Shape g = Layout();
    ui.Rect(0, 0, g.W, g.H, 0x50000000);

    // Under the row, at its value; above it when there is no room below.
    const float rowTop = RowTop(Selected);
    float w, h;
    if (PopupKind == Popup::Choice)
    {
        w = 240;
        const int n = ChoiceCount(d);
        for (int i = 0; i < n; i++)
            w = std::max(w, Font.Measure(LabelOf(d, i, GameKeyName).c_str(), 17, FontWeight::Medium) + 80);
        w = std::min(w, g.RowW - 40);
        h = n * kItemH + 2 * kPopupPad;
    }
    else if (PopupKind == Popup::Palette)
    {
        w = kPaletteColumns * kPaletteCell + 2 * kPopupPad;
        h = kUserColors / kPaletteColumns * kPaletteCell + 2 * kPopupPad;
    }
    else if (PopupKind == Popup::Date)
    {
        w = 400;
        h = 2 * kNumberLineH + 14;
    }
    else
    {
        w = 300;
        h = 100;
    }
    const float x = g.ValueRight + 12 - w;
    float y = rowTop + kRowH + 8;
    if (y + h > g.ListBottom)
    {
        // In portrait, where neither has room, it goes over the help's text:
        // the longest list does not reach the pictures below that.
        const float above = rowTop - 8 - h;
        if (!g.Tall || above >= 8)
            y = std::max(8.f, above);
    }
    PopupBox = {x, y, w, h};

    // The row stays visible over the dimming.
    ui.Rect(g.RowX, rowTop, g.RowW, kRowH, c.Selection, 12);
    ui.Outline(g.RowX - 3, rowTop - 3, g.RowW + 6, kRowH + 6, c.Accent, 15, 3);
    Font.Draw(ui, g.RowX + 24, rowTop + 17, T(d.Name), 18, c.Ink, FontWeight::Regular, g.RowW - w - 48);

    ui.Rect(x, y + 4, w, h, 0x40000000, 16);
    ui.Rect(x, y, w, h, c.Panel, 16);
    ui.Outline(x, y, w, h, c.Line, 16, 1);

    if (PopupKind == Popup::Choice)
    {
        PopupItemsTop = y + kPopupPad;
        const int current = Value(d.Id);
        for (int i = 0; i < ChoiceCount(d); i++)
        {
            const float iy = PopupItemsTop + i * kItemH;
            if (i == PopupValue)
            {
                ui.Rect(x + kPopupPad, iy + 2, w - 2 * kPopupPad, kItemH - 4, c.Selection, 11);
                ui.Outline(x + kPopupPad, iy + 2, w - 2 * kPopupPad, kItemH - 4, c.Accent, 11, 2);
            }
            // The value now has a dot.
            if (i == current)
                ui.Rect(x + 22, iy + kItemH / 2 - 4, 8, 8, c.Accent, 4);
            Font.Draw(ui, x + 42, iy + 12, LabelOf(d, i, GameKeyName).c_str(), 17, i == current ? c.Accent : c.Ink,
                      i == current ? FontWeight::Medium : FontWeight::Regular, w - 42 - 16);
        }
        return;
    }

    if (PopupKind == Popup::Palette)
    {
        PopupItemsTop = y + kPopupPad;
        const int current = Value(d.Id);
        for (int i = 0; i < kUserColors; i++)
        {
            const float cx = x + kPopupPad + i % kPaletteColumns * kPaletteCell;
            const float cy = PopupItemsTop + i / kPaletteColumns * kPaletteCell;
            ui.Rect(cx + 7, cy + 7, kPaletteCell - 14, kPaletteCell - 14, kUserColor[i], 9);
            ui.Outline(cx + 7, cy + 7, kPaletteCell - 14, kPaletteCell - 14, c.Line, 9, 1);
            // The value now has a dot, on a ground of its own.
            if (i + 1 == current)
            {
                ui.Rect(cx + kPaletteCell / 2 - 7, cy + kPaletteCell / 2 - 7, 14, 14, c.Panel, 7);
                ui.Rect(cx + kPaletteCell / 2 - 4, cy + kPaletteCell / 2 - 4, 8, 8, c.Accent, 4);
            }
            if (i + 1 == PopupValue)
                ui.Outline(cx + 2, cy + 2, kPaletteCell - 4, kPaletteCell - 4, c.Accent, 13, 3);
        }
        return;
    }

    // A number: - value +.
    const float bw = 56, bh = 48;
    auto button = [&](const Box& b, const char* label, bool enabled) {
        ui.Rect(b.X, b.Y, b.W, b.H, enabled ? c.Active : c.Panel, 12);
        ui.Outline(b.X, b.Y, b.W, b.H, enabled ? c.Line : c.Active, 12, 1);
        const float lw = Font.Measure(label, 26, FontWeight::Medium);
        Font.Draw(ui, b.X + (b.W - lw) / 2, b.Y + 6, label, 26, enabled ? c.Ink : c.Faint, FontWeight::Medium);
    };
    auto line = [&](int i, float left, float by, int value, bool canDown, bool canUp, u32 ink) {
        MinusBox[i] = {left, by, bw, bh};
        PlusBox[i] = {x + w - 16 - bw, by, bw, bh};
        NumberBox[i] = {left + bw + 8, by, PlusBox[i].X - left - bw - 16, bh};
        button(MinusBox[i], "\xE2\x88\x92", canDown); // U+2212
        button(PlusBox[i], "+", canUp);
        const std::string v = std::to_string(value);
        const float vw = Font.Measure(v.c_str(), 28, FontWeight::Medium);
        Font.Draw(ui, NumberBox[i].X + (NumberBox[i].W - vw) / 2, by + 6, v.c_str(), 28, ink, FontWeight::Medium);
    };
    if (PopupKind == Popup::Date)
    {
        // The month and the day, one below the other: the one that Left and
        // Right change is marked.
        const char* names[2] = {T("Month"), T("Day")};
        for (int i = 0; i < 2; i++)
        {
            const float ly = y + 7 + i * kNumberLineH;
            const bool on = i == PopupField;
            if (on)
                ui.Rect(x + kPopupPad, ly, w - 2 * kPopupPad, kNumberLineH, c.Selection, 14);
            Font.Draw(ui, x + 24, ly + 19, names[i], 17, on ? c.Ink : c.Dim, FontWeight::Regular, 150);
            line(i, x + 180, ly + 7, i ? PopupValue % 100 : PopupValue / 100, true, true, on ? c.Accent : c.Ink);
        }
        return;
    }
    // And its range.
    line(0, x + 16, y + 14, PopupValue, PopupValue > d.Min, PopupValue < d.Max, c.Accent);
    char range[32];
    snprintf(range, sizeof(range), "%d \xE2\x80\x93 %d", d.Min, d.Max); // en dash
    const float rw = Font.Measure(range, 14);
    Font.Draw(ui, x + (w - rw) / 2, y + h - 30, range, 14, c.Dim);
}

void SettingsScreen::DrawButtons(UiRender& ui)
{
    if (Shown != Level::Category || (SettingCategory)Category != SettingCategory::Input || Rows.empty())
        return;
    const Row& r = Rows[Selected];
    Bind selected = r.IsBind ? r.BindId : Bind::Count;
    if (r.IsSetting && (r.Id == SettingId::FastForwardMode || r.Id == SettingId::FastForwardSpeed))
        selected = Bind::FastForward;
    if (r.IsSetting && r.Id >= SettingId::StickPointer && r.Id <= SettingId::PointerSize)
        selected = Bind::PointerTouch;
    const Box box = Layout().Map;
    ButtonMap::DrawSmall(ui, Font, ButtonsShown(), GripShown(), selected, box.X, box.Y, box.W, box.H);
}

void SettingsScreen::DrawGripNote(UiRender& ui)
{
    if (Shown != Level::Category || Rows.empty() || !Rows[Selected].IsSetting || Rows[Selected].Id != SettingId::GbaSlot)
        return;
    // In the open list, what the highlighted value would give.
    if (!HasGuitarGrip(PopupKind == Popup::Choice ? PopupValue : Value(SettingId::GbaSlot)))
        return;

    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    const float x = g.Preview.X, w = g.Preview.W, bottom = g.Footer.Y - 8;
    const float textX = g.Help.X + kHelpMargin, textW = g.Help.W - 2 * kHelpMargin;
    const char* text = T("In the slot, the Guitar Grip takes these buttons over. See Input > Button layout.");
    constexpr float kSize = 15, kPad = 14, kTitleH = 28, kGripH = 40;
    const float textH = Font.WrappedHeight(textW, text, kSize);
    // Without the sentence where the help is long (with the game running).
    const float most = bottom - (HelpBottom + 8), full = kPad + kTitleH + kGripH + textH + kPad;
    const bool told = full <= most;
    const float h = told ? full : kPad + kTitleH + kGripH + 4, y = bottom - h;
    ui.Rect(x, y, w, h, c.Ground, 14);
    Font.Draw(ui, textX, y + kPad, T("The buttons change"), 17, c.Accent, FontWeight::Medium, textW);
    ButtonMap::DrawGrip(ui, Font, ButtonsShown(), textX, y + kPad + kTitleH + kGripH / 2 - 2, textW);
    if (told)
        Font.DrawWrapped(ui, textX, y + kPad + kTitleH + kGripH, textW, text, kSize, c.Ink);
    GripNoteTop = y;
}

void SettingsScreen::DrawFooter(UiRender& ui)
{
    const Palette& c = Theme::Colors();
    const Shape g = Layout();
    ui.Rect(0, g.Footer.Y, g.Footer.W, g.Footer.H, c.Sidebar);
    ui.Rect(0, g.Footer.Y, g.Footer.W, 1, c.Line);

    Hints.clear();
    auto add = [&](const char* key, const char* label, u64 button) { Hints.push_back({key, T(label), button, 0, 0, 0, 0}); };
    const char* left = nullptr;
    if (Prompt.Open)
    {
        add("A", "Choose", HidNpadButton_A);
        add("B", "Cancel", HidNpadButton_B);
    }
    else if (PopupKind == Popup::Choice)
    {
        add("A", "Select", HidNpadButton_A);
        add("B", "Cancel", HidNpadButton_B);
        left = T("Up / Down: choose");
    }
    else if (PopupKind == Popup::Palette)
    {
        add("A", "Select", HidNpadButton_A);
        add("B", "Cancel", HidNpadButton_B);
        left = T("Favorite color");
    }
    else if (PopupKind == Popup::Number || PopupKind == Popup::Date)
    {
        add("A", "OK", HidNpadButton_A);
        add("B", "Cancel", HidNpadButton_B);
        left = T("Left / Right: adjust");
    }
    else if (Shown == Level::Home)
    {
        if (Category < Categories())
            add("A", "Open", HidNpadButton_A);
        else if (Cfg.HasGame(GameKeyName))
            add("A", "Remove", HidNpadButton_A);
        add("B", "Close", HidNpadButton_B);
        left = T(GameKeyName.empty() ? "Settings for every game" : "Settings for this game only");
    }
    else if (Shown == Level::Map)
    {
        add("B", "Back", HidNpadButton_B);
        left = T(HasGuitarGrip(Value(SettingId::GbaSlot)) ? "With the Guitar Grip in the GBA slot."
                 : GameKeyName.empty()                    ? "Settings for every game"
                 : Cfg.OverridesBinds(GameKeyName)        ? "This game has buttons of its own."
                                                          : "Uses the buttons of all games.");
    }
    else if (!Rows.empty() && Rows[Selected].IsBind)
    {
        const Bind b = Rows[Selected].BindId;
        if (BindChangeable(b))
        {
            add("A", "Change", HidNpadButton_A);
            if (Config::BindClearable(b) && Cfg.GetBind(b, GameKeyName))
                add("X", "Clear", HidNpadButton_X);
            if (!GameKeyName.empty() ? Cfg.OverridesBind(b, GameKeyName) : Cfg.GetBind(b) != Binding(b).Default)
                add("Y", GameKeyName.empty() ? "Default" : "Use all games", HidNpadButton_Y);
        }
        add("B", "Back", HidNpadButton_B);
    }
    else
    {
        if (Changeable())
        {
            const SettingId id = Rows[Selected].Id;
            const SettingType type = Setting(id).Type;
            add("A", type == SettingType::Choice ? "Choose" : (type == SettingType::Number ? "Adjust" : "Change"),
                HidNpadButton_A);
            if (!GameKeyName.empty() ? Overridden(id) : Cfg.Get(id) != Setting(id).Default)
                add("Y", GameKeyName.empty() ? "Default" : "Use all games", HidNpadButton_Y);
        }
        else if (!Rows.empty() && Rows[Selected].IsGbaRom && Rows[Selected].Disabled.empty())
            add("A", "Choose", HidNpadButton_A);
        else if (!Rows.empty() && Rows[Selected].IsText && Rows[Selected].Disabled.empty())
        {
            add("A", "Change", HidNpadButton_A);
            if (!Cfg.UserText(Rows[Selected].TextId).empty())
                add("Y", "Default", HidNpadButton_Y);
        }
        else if (!Rows.empty() && Rows[Selected].IsMap)
            add("A", "Open", HidNpadButton_A);
        else if (!Rows.empty() && Rows[Selected].IsReset && Rows[Selected].Disabled.empty())
            add("A", "Reset all", HidNpadButton_A);
        else if (!Rows.empty() && Rows[Selected].IsAccount && Rows[Selected].Disabled.empty() &&
                 Account.Now != Achievements::Account::State::LoggingIn)
            add("A", Account.Now == Achievements::Account::State::LoggedIn ? "Log out" : "Log in", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
    }
    if (!left && Shown == Level::Category)
        left = T(GameKeyName.empty() ? "Settings for every game  \xC2\xB7  L / R: categories"
                                     : "Settings for this game only  \xC2\xB7  L / R: categories");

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

    if (g.Tall)
        right = g.W;
    if (left)
        Font.Draw(ui, 28, g.LeftY, left, 16, c.Dim, FontWeight::Regular, std::max(0.f, right - 28 - 16));
}

}

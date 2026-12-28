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

#ifndef SWITCH2_CONFIG_H
#define SWITCH2_CONFIG_H

#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <switch/types.h>

namespace Switch2
{

// Every setting the frontend keeps. The order is the order of the rows in
// the settings screen, within each category.
enum class SettingId
{
    // Emulation
    Console,
    DirectBoot,
    Resume,
    JIT,
    JITBlockSize,
    JITBranch,
    JITLiteral,
    Cheats,
    GbaSlot,
    UserLanguage, // the DS user information, with Config::UserText
    UserBirthday,
    UserColor,
    // Display
    AutoRotate,
    SwitchPosition,
    ScreenLayout,
    ScreenSizing,
    GameRotation,
    RotateButtons,
    ScreenGap,
    ScreenSwap,
    AspectTop,
    AspectBottom,
    IntegerScaling,
    Filtering,
    Renderer,
    RenderScale,
    BetterPolygons,
    EdgeMarking,
    OutputResolution,
    // Audio
    AudioLatency,
    MicInput,
    // Input (the buttons themselves are Bind values)
    FastForwardMode,
    FastForwardSpeed,
    Rumble,
    StickPointer,
    PointerSpeed,
    PointerStyle,
    PointerSize,
    // Performance
    CpuClock,
    GpuClock,
    Overlay,
    OverlayDetails,
    FrameDelay,
    Pacing,
    FrameQueue,
    // Interface
    Language,
    FileNames,
    ConfirmActions,
    MenuSounds,
    CheckUpdates,
    // RetroAchievements (the account is not a setting: Achievements)
    Achievements,
    AchievementProgress,
    UnlockSound,
    Count,
};

enum class SettingCategory { Emulation, Display, Audio, Input, Performance, Interface, Achievements, Count };
const char* CategoryName(SettingCategory category);
const char* CategoryHelp(SettingCategory category);

enum class SettingType { Toggle, Choice, Number, Date };

// A setting's value is an int: 0/1 for a toggle, the index of the choice,
// the number itself, or a day of the year as month * 100 + day (0: none).
struct SettingDef
{
    SettingId Id;
    SettingCategory Category;
    SettingType Type;
    const char* Key;    // in config.ini
    const char* Name;   // in the settings screen
    const char* Help;   // the help panel's text
    bool PerGame;       // may be set for one game
    int Default;
    // Choice: the values as written to config.ini, and as shown.
    std::vector<const char*> Values;
    std::vector<const char*> Labels;
    // Number: the range.
    int Min = 0, Max = 0;

    int Clamp(int value) const;
    // As shown, in the interface's language: "On", "Off", the choice's
    // label or the number. Name and Help are English: show them with T().
    std::string Label(int value) const;
};

const SettingDef& Setting(SettingId id);

// Settings that make the console (the Emulation ones but Cheats and Resume, and
// the renderer's): a change waits for the next game start.
bool AppliesAtNextStart(SettingId id);

// Values of every setting.
using SettingValues = std::array<int, (size_t)SettingId::Count>;

// Choice indices, in the order of their SettingDef::Values.
enum ConsoleChoice { kConsoleDS, kConsoleDSi };
enum CpuClockChoice { kClockSystem, kClockMax }; // also GpuClock
enum ResumeChoice { kResumeOff, kResumeAsk, kResumeAlways };
// UserLanguage: Auto, then Firmware::Language's. UserColor: Default (the
// firmware's own), then the sixteen colors of the DS's own settings.
constexpr int kUserLanguageAuto = 0;
constexpr int kUserColors = 16;
extern const u32 kUserColor[kUserColors]; // 0xAARRGGBB, as UiRender's
enum FrameDelayChoice { kDelayAuto, kDelayOff };
enum FilterChoice { kFilterNearest, kFilterLinear };
enum AspectChoice { kAspect4x3, kAspect16x9 };
enum FastForwardModeChoice { kFastForwardHold, kFastForwardToggle };
enum LanguageChoice
{
    kLanguageSystem,
    kLanguageEnglish,
    kLanguageJapanese,
    kLanguageFrench,
    kLanguageGerman,
    kLanguageItalian,
    kLanguageSpanish,
    kLanguageChinese,
    kLanguageKorean,
};
enum OutputResolutionChoice { kOutput1080p, kOutput720p };
// What is in the DS's GBA slot (GbaSlot). Auto: the add-on the game is known
// to use (AutoGbaAddon, GbaAuto.h), otherwise nothing. Game: the GBA ROM of
// Config::GbaRom. The others are the core's add-ons (GBACart::LoadAddon).
enum GbaSlotChoice
{
    kGbaAuto,
    kGbaNone,
    kGbaGame,
    kGbaRumble,
    kGbaExpansion,
    kGbaSolar1,
    kGbaSolar2,
    kGbaSolar3,
    kGbaGuitar,
    kGbaMotion,
    kGbaMotionHomebrew,
    kGbaChoices,
};
// What a GBA game in the slot is for, and where its save is (without the
// file the GBA game has no save): the help of the in-game menu's GBA slot
// page and of Settings' GBA game row (English, for T()).
inline constexpr const char* kGbaGameHelp =
    "Some DS games read the GBA game in the slot, such as Pok\xC3\xA9mon Diamond, Pearl, Platinum, "
    "HeartGold and SoulSilver (Pal Park). The save file (.sav) of the same name next to the ROM is read. A "
    "copy of the save is kept as .sav.bak before the first write of each session.";
// Rumble: the Switch's vibration for the Rumble Pak.
enum RumbleChoice { kRumbleOff, kRumbleWeak, kRumbleStrong };
enum RendererChoice { kRendererSoftware, kRendererOpenGL };
// RenderScale: the index is the scale factor less one (1x to 4x).
constexpr int kMaxRenderScale = 4;
// FastForwardSpeed: 2x, 3x, 4x, or as fast as each frame's time allows.
enum FastForwardSpeedChoice { kFastForward2x, kFastForward3x, kFastForward4x, kFastForwardMax };
// PointerSpeed, PointerStyle, PointerSize: the right stick's pointer, as
// TouchPointer's kTravel, Style and kSizes.
// SwitchPosition: how the console is held, when AutoRotate (the motion
// sensor, see Tilt) is off; the game, touch, the in-game menu and the
// messages turn with it. GameRotation: the DS's pictures only, for
// games played with the DS held sideways.
enum SwitchPositionChoice { kPositionLandscape, kPositionLeftUp, kPositionRightUp, kPositionUpsideDown };
enum GameRotationChoice { kGameUpright, kGameLeft, kGameRight, kGame180 };
// Either of them in quarter turns clockwise on the Switch's screen, the
// values of ScreenRotation (ScreenLayout.h) and View::Turn.
inline int QuarterTurns(int choice)
{
    static const int kTurns[4] = {0, 3, 1, 2};
    return kTurns[choice & 3];
}
// The choice for a number of quarter turns.
inline int ChoiceOfTurns(int turns)
{
    static const int kChoices[4] = {0, 2, 3, 1};
    return kChoices[turns & 3];
}
// ScreenLayout: as the player sees the screens in landscape; in portrait they
// are stacked (SetupLayout). Stacked is ScreenLayout.h's natural
// layout: with the game turned left or right, the screens stand side by side,
// as on a DS held that way.
enum LayoutChoice { kLayoutStacked, kLayoutSideBySide, kLayoutHybrid };
// ScreenSizing uses the order of ScreenSizing (ScreenLayout.h);
// Pacing that of the Pacing enum in main.cpp; FrameQueue that of FrameQueue
// (Video.h); AudioLatency that of Audio::kTargets.

// The pixel gap for each ScreenGap choice.
int ScreenGapPixels(int choice);

// Switch buttons as bits, the same as libnx's HidNpadButton (Controls.cpp
// checks), so that this file does not need the libnx headers.
namespace Button
{
constexpr u64 A = 1ull << 0, B = 1ull << 1, X = 1ull << 2, Y = 1ull << 3;
constexpr u64 StickL = 1ull << 4, StickR = 1ull << 5;
constexpr u64 L = 1ull << 6, R = 1ull << 7, ZL = 1ull << 8, ZR = 1ull << 9;
constexpr u64 Plus = 1ull << 10, Minus = 1ull << 11;
constexpr u64 Left = 1ull << 12, Up = 1ull << 13, Right = 1ull << 14, Down = 1ull << 15;
constexpr u64 StickLLeft = 1ull << 16, StickLUp = 1ull << 17, StickLRight = 1ull << 18, StickLDown = 1ull << 19;
constexpr u64 StickRLeft = 1ull << 20, StickRUp = 1ull << 21, StickRRight = 1ull << 22, StickRDown = 1ull << 23;
constexpr u64 LeftSL = 1ull << 24, LeftSR = 1ull << 25, RightSL = 1ull << 26, RightSR = 1ull << 27;
constexpr u64 All = (1ull << 28) - 1; // the ones that can be bound
}

// What the buttons do: the twelve DS keys, in melonDS's key order (bit 0 =
// A ... bit 11 = Y), then the frontend's hotkeys.
enum class Bind
{
    DSA, DSB, DSSelect, DSStart, DSRight, DSLeft, DSUp, DSDown, DSR, DSL, DSX, DSY,
    Menu, QuickSave, QuickLoad, FastForward, Mic,
    // The right stick's pointer touches the screen (while held, and only with
    // StickPointer on).
    PointerTouch,
    // The GBA slot's add-ons: the solar sensor's light (fire once per
    // press), and the Guitar Grip's four buttons (while held, and only with
    // the grip in the slot).
    SunUp, SunDown, GuitarGreen, GuitarRed, GuitarYellow, GuitarBlue,
    Count,
};
constexpr int kDSKeyCount = 12;
constexpr int kHotkeyCount = (int)Bind::Count - kDSKeyCount;

// A DS key is pressed by any of its buttons; a hotkey needs all of its
// buttons held together.
struct BindDef
{
    Bind Id;
    const char* Key;  // in config.ini
    const char* Name; // in the settings screen
    const char* Help;
    u64 Default;
    bool Hotkey;
};
// Name and Help are English: show them with T().
const BindDef& Binding(Bind id);
// The order of the rows in the settings screen.
const std::vector<Bind>& BindingRows();

using BindValues = std::array<u64, (size_t)Bind::Count>;

// The buttons as they work with the right stick's pointer on or off. On: the
// stick and the pointer's button do nothing else, whatever they are set to.
// Off: PointerTouch has no buttons.
BindValues WithPointer(BindValues binds, bool pointer);

// "ZL + L" (together) or "Right / LS Right" (any of them); "None" for 0.
std::string ButtonsLabel(u64 buttons, bool together);
// "ZL+L" as in config.ini, "none" for 0; and back (false if a name is unknown).
std::string ButtonsToText(u64 buttons);
bool ButtonsFromText(const std::string& text, u64& buttons);

// The settings and buttons, in sdmc:/switch/melonDS-NX2/config.ini: one value of each
// for all games, and values that one game overrides, in a section per game
// ([game:IRBK], or [file:name.nds] for ROMs without a proper game code).
// Lines it does not know are kept as they are.
class Config
{
public:
    void Load();
    // Writes the file when something changed since the last load or save:
    // to config.ini.tmp first, then in place of config.ini, so that a crash
    // mid-write leaves one whole file.
    bool Save();
    bool Dirty() const { return Changed; }

    // All games.
    int Get(SettingId id) const { return Global[(size_t)id]; }
    void Set(SettingId id, int value);
    void Reset(SettingId id) { Set(id, Setting(id).Default); }
    // GbaSlot is Auto or Empty (shown as Off) for all games: any other
    // cartridge is for one game, so only a game can have it. Set and Load
    // ignore other values.
    static bool AllowedForAllGames(SettingId id, int value)
    {
        return id != SettingId::GbaSlot || value == kGbaAuto || value == kGbaNone;
    }

    // One game, by GameKey(); an empty key means all games.
    SettingValues Effective(const std::string& game) const;
    int Get(SettingId id, const std::string& game) const;
    bool Overrides(SettingId id, const std::string& game) const;
    void SetGame(SettingId id, const std::string& game, int value);
    void ClearGame(SettingId id, const std::string& game);
    void ClearGame(const std::string& game);
    bool HasGame(const std::string& game) const;

    // A whole category, Input with the buttons: for all games back to the
    // defaults, for one game without values of its own there. Whether that
    // would change anything, and doing it.
    bool CanReset(SettingCategory category, const std::string& game) const;
    void Reset(SettingCategory category, const std::string& game);

    // The buttons, for all games and one game's own, as with the settings;
    // but Menu is for all games only: the way out is the same everywhere.
    static bool BindPerGame(Bind id) { return id != Bind::Menu; }
    // Nor can it be without buttons: nothing else opens the in-game menu.
    // The pointer's button is not cleared either: the pointer has its own switch.
    static bool BindClearable(Bind id) { return id != Bind::Menu && id != Bind::PointerTouch; }
    u64 GetBind(Bind id) const { return Binds[(size_t)id]; }
    const BindValues& GetBinds() const { return Binds; }
    void SetBind(Bind id, u64 buttons);
    void ResetBind(Bind id) { SetBind(id, Binding(id).Default); }
    u64 GetBind(Bind id, const std::string& game) const { return EffectiveBinds(game)[(size_t)id]; }
    BindValues EffectiveBinds(const std::string& game) const;
    bool OverridesBind(Bind id, const std::string& game) const;
    bool OverridesBinds(const std::string& game) const; // any of them
    void SetGameBind(Bind id, const std::string& game, u64 buttons);
    void ClearGameBind(Bind id, const std::string& game);

    // The GBA ROM of a game's GBA slot (kGbaGame): gba.rom in the game's
    // section, beside its GbaSlot. Empty when none was chosen.
    std::string GbaRom(const std::string& game) const;
    void SetGbaRom(const std::string& game, const std::string& path);

    // Whether Load read a file of 2.0 or before and moved its rotation to
    // today's settings (MoveOldRotation; Save then writes a new one), and
    // whose settings have another value now, all games first; often nobody.
    // For the window that tells about it (UpdateNotice).
    struct MovedRotation
    {
        std::string Game; // GameKey(); empty for all games
        int Degrees;      // the rotation it had
        int Position;     // SwitchPositionChoice now
    };
    bool FromOldFile() const { return OldFile; }
    const std::vector<MovedRotation>& MovedRotations() const { return Moved; }

    // The rest of the DS user information, for all games, as UTF-8; empty when
    // not set. In the category Emulation (Reset).
    enum class UserTextId { Name, Message };
    std::string UserText(UserTextId id) const;
    void SetUserText(UserTextId id, const std::string& text);

    // A line of [global] that is no setting of the table, kept as text:
    // values such as wifi.mac and the debug.* switches written by hand. ""
    // when there is none. SetExtra adds or replaces one.
    std::string Extra(const std::string& key) const;
    void SetExtra(const std::string& key, const std::string& value);

    // The section name of a game: "game:" and its game code when that is
    // four letters or digits, otherwise "file:" and the ROM's file name
    // (homebrew often has "####" or nothing).
    static std::string GameKey(const char* gameCode, const std::string& romPath);
    // The same, reading the game code from the ROM's header.
    static std::string GameKeyForROM(const std::string& romPath);

private:
    struct Section
    {
        std::map<SettingId, int> Values;
        std::map<Bind, u64> Binds; // of a game; those for all games are Config::Binds
        // Lines of this section that are not known settings, kept in order.
        std::vector<std::pair<std::string, std::string>> Extra;
        // The one rotation there was up to 2.0 (ScreenRotation): see
        // MoveOldRotation.
        int OldRotation = -1;
    };

    void ParseLine(Section& section, const std::string& key, const std::string& value, int line);
    // A non-setting line of a section; "" when there is none. Set adds or
    // replaces it (an empty value removes it).
    static std::string SectionExtra(const Section& section, const std::string& key);
    bool SetSectionExtra(Section& section, const std::string& key, const std::string& value);
    void WriteSection(FILE* f, const Section& section, bool all) const;
    // Up to 2.0, screen.rotation turned the screens and the layout went by
    // the Switch's own sides: makes it the Switch position, where the screens
    // stay where they were. (Not with vertical or hybrid at 90 or 270 degrees:
    // those made the screens small, and are stacked now.)
    void MoveOldRotation();
    // The right stick's pointer is on by default, and takes the stick from
    // everything else set to it (WithPointer). A file from before there was a
    // pointer, with something set to the stick, starts with it off: for all
    // games, or for the game whose own buttons they are.
    void KeepRightStick();

    SettingValues Global = Defaults();
    BindValues Binds = DefaultBinds();
    Section GlobalSection;
    std::map<std::string, Section> Games; // by GameKey()
    // Sections the file had that are neither [global] nor a game, kept.
    std::vector<std::pair<std::string, Section>> Others;
    bool OldFile = false;
    std::vector<MovedRotation> Moved;
    bool Changed = false;

    static SettingValues Defaults();
    static BindValues DefaultBinds();
};

}

#endif

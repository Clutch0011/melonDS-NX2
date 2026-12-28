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

#include "Config.h"

#include <algorithm>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "Archive.h"
#include "Lang.h"
#include "Log.h"
#include "UserInfo.h"
#include "Util.h"

namespace Switch2
{

namespace
{

constexpr const char* kFileName = "config.ini";
constexpr const char* kTempName = "config.ini.tmp";
constexpr const char* kGbaRomKey = "gba.rom"; // Config::GbaRom
constexpr const char* kUserTextKeys[] = {"user.name", "user.message"}; // Config::UserText
// Every file up to 2.0 has it, none since: see MoveOldRotation.
constexpr const char* kOldRotationKey = "screen.rotation";

const int kGapPixels[] = {0, 1, 8, 16, 32, 64, 90, 128};

std::vector<SettingDef> MakeSettings()
{
    using C = SettingCategory;
    using T = SettingType;
    using S = SettingId;
    std::vector<SettingDef> s;

    // ------------------------------------------------------------ Emulation
    s.push_back({S::Console, C::Emulation, T::Choice, "console", "Console",
                 "The console to emulate. DSi mode gives DSi-enhanced games their DSi features and runs "
                 "DSiWare, but it is less accurate and a little slower. Without DSi BIOS files it uses "
                 "the built-in FreeBIOS and boots games directly. Changes from the next game you start.",
                 true, kConsoleDS, {"ds", "dsi"}, {"DS", "DSi (experimental)"}});
    s.push_back({S::DirectBoot, C::Emulation, T::Toggle, "direct_boot", "Boot directly",
                 "Starts the game at once. When off, the DS menu (the firmware) comes first, as on a real "
                 "console; that needs the BIOS and firmware files of the console you emulate.",
                 true, 1});
    s.push_back({S::Resume, C::Emulation, T::Choice, "resume", "Resume",
                 "When you close a game, or the app during a game, your place is kept, and the next start goes on "
                 "from there. Ask shows the place first and can also start over; Always goes on at once. The place "
                 "is a file of about 19 MB next to the ROM, one for each game. When the game's save file has "
                 "changed since, the game starts over, so that no save is lost. When off, nothing is kept, and "
                 "closing a game deletes its earlier place.",
                 true, kResumeAsk, {"off", "ask", "always"}, {"Off", "Ask", "Always"}});
    s.push_back({S::JIT, C::Emulation, T::Toggle, "jit", "JIT recompiler",
                 "Translates the DS's ARM code to Switch code as it runs, which is much faster than "
                 "interpreting it one instruction at a time. Turn it off to compare, or if a game "
                 "misbehaves. Changes from the next game you start.",
                 true, 1});
    s.push_back({S::JITBlockSize, C::Emulation, T::Number, "jit.block_size", "Maximum block size",
                 "How many instructions the JIT translates in one piece. Smaller blocks can help games "
                 "that depend on exact timing, at some cost in speed.",
                 true, 32, {}, {}, 1, 32});
    s.push_back({S::JITBranch, C::Emulation, T::Toggle, "jit.branch_optimisations", "Branch optimisations",
                 "Lets the JIT follow branches inside a block and skip idle loops. Turn it off if a game "
                 "hangs or runs at the wrong speed with the JIT only.",
                 true, 1});
    s.push_back({S::JITLiteral, C::Emulation, T::Toggle, "jit.literal_optimisations", "Literal optimisations",
                 "Lets the JIT read constants from the code at translation time. Turn it off if a game "
                 "that changes its own code misbehaves with the JIT only.",
                 true, 1});
    s.push_back({S::Cheats, C::Emulation, T::Toggle, "cheats", "Cheats",
                 "Runs the enabled Action Replay codes of the game's cheat file: the .mch file next to the "
                 "ROM, in the format of melonDS on PC. Choose the codes in the menu during the game.",
                 true, 0});
    s.push_back({S::GbaSlot, C::Emulation, T::Choice, "gba.slot", "GBA slot",
                 "Sets the pak in the DS's GBA slot. Auto puts in the Rumble Pak, the Memory Expansion Pak, the "
                 "Guitar Grip or the Motion Pack for a game known to use it, and nothing for the others. A GBA game "
                 "unlocks extras in some DS games (Pok\xC3\xA9mon Diamond, Pearl, Platinum, HeartGold and "
                 "SoulSilver...); its ROM can be chosen in the GBA game row below or in the in-game menu under GBA "
                 "slot. The add-ons: the Rumble Pak (the Switch vibrates), the Memory Expansion Pak (DS Browser), "
                 "Boktai's solar sensor, the Guitar Grip (Guitar Hero: On Tour) and the Motion Pack (Tony Hawk's "
                 "Motion). Not available in DSi mode.",
                 true, kGbaAuto,
                 {"auto", "none", "game", "rumble", "expansion", "solar1", "solar2", "solar3", "guitar",
                  "motion", "motion_homebrew"},
                 {"Auto", "Empty", "GBA game", "Rumble Pak", "Memory Expansion Pak", "Solar sensor (Boktai 1)",
                  "Solar sensor (Boktai 2)", "Solar sensor (Boktai 3)", "Guitar Grip", "Motion Pack",
                  "Motion Pak (homebrew)"}});
    s.push_back({S::UserLanguage, C::Emulation, T::Choice, "user.language", "DS language",
                 "The language a DS is set to. Games with several languages start in it, those that do not know "
                 "Chinese or Korean in English then. Auto takes the language of the menus (English for Chinese and "
                 "Korean), or the one in the firmware file if there is one. A game that goes on from where you "
                 "closed it, or from a save state, keeps the language it had. Changes from the next game you start.",
                 true, kUserLanguageAuto, {"auto", "ja", "en", "fr", "de", "it", "es", "zh", "ko"},
                 // Each language by its own name (not translated: see Label).
                 {"Auto", "\u65E5\u672C\u8A9E", "English", "Fran\u00E7ais", "Deutsch", "Italiano", "Espa\u00F1ol",
                  "\u7B80\u4F53\u4E2D\u6587", "\uD55C\uAD6D\uC5B4"}});
    s.push_back({S::UserBirthday, C::Emulation, T::Date, "user.birthday", "Birthday",
                 "The birthday of the DS's user. A few games do something special on that day. Without one it is "
                 "January 1, or the one in the firmware file. Changes from the next game you start.",
                 false, 0});
    s.push_back({S::UserColor, C::Emulation, T::Choice, "user.color", "Favorite color",
                 "The favorite color of the DS's user, one of the sixteen in the DS's own settings. The DS menu and "
                 "some games use it. Without one it is the first, or the one in the firmware file. Changes from the "
                 "next game you start.",
                 false, 0,
                 {"auto", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15"},
                 {"Default", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16"}});

    // -------------------------------------------------------------- Display
    s.push_back({S::AutoRotate, C::Display, T::Toggle, "screen.auto_rotate", "Auto-rotate",
                 "Turns everything on the screen as you turn the Switch, in all four directions, and touch with "
                 "it. On a TV it stays in landscape. Turn it off to choose the direction yourself under Switch "
                 "position.",
                 true, 1});
    s.push_back({S::SwitchPosition, C::Display, T::Choice, "screen.position", "Switch position",
                 "How you hold the Switch. Everything on the screen is turned to match, and touch with it. In "
                 "portrait each DS screen is as wide as the Switch's screen.",
                 true, kPositionLandscape, {"landscape", "left_up", "right_up", "upside_down"},
                 {"Landscape", "Portrait, left side up", "Portrait, right side up", "Upside down"}});
    s.push_back({S::ScreenLayout, C::Display, T::Choice, "screen.layout", "Layout",
                 "How the two DS screens are arranged. Hybrid shows one screen large and both small beside it. "
                 "Side by side and Hybrid apply only in landscape: in portrait the screens are stacked, "
                 "whatever is chosen here.",
                 true, kLayoutStacked, {"stacked", "horizontal", "hybrid"},
                 {"Stacked", "Side by side", "Hybrid"}});
    s.push_back({S::ScreenSizing, C::Display, T::Choice, "screen.sizing", "Sizing",
                 "How the space is shared between the screens. Auto makes the screen the game draws its "
                 "main picture on larger, and both even when it shows 3D on both.",
                 true, 0, {"even", "top", "bottom", "auto", "top_only", "bottom_only"},
                 {"Even", "Emphasise top", "Emphasise bottom", "Auto", "Top only", "Bottom only"}});
    s.push_back({S::GameRotation, C::Display, T::Choice, "screen.game_rotation", "Game rotation",
                 "Turns the DS's pictures only, for games played with the DS held sideways like a book. Left "
                 "puts the touch screen on the right, Right puts it on the left. The menus stay as they are. To "
                 "hold the Switch itself upright, use Switch position.",
                 true, kGameUpright, {"off", "left", "right", "180"},
                 {"Off", "Left", "Right", "180\xC2\xB0"}});
    s.push_back({S::RotateButtons, C::Display, T::Toggle, "screen.rotate_buttons", "Turn buttons too",
                 "Turns the D-pad and A, B, X and Y with the screens, so that up on the D-pad is up as you "
                 "hold the Switch turned, with the Joy-Con attached. In the menus the D-pad turns, and A, "
                 "B, X and Y stay as printed on the buttons. When off, they work as with the Switch held normally.",
                 true, 0});
    s.push_back({S::ScreenGap, C::Display, T::Choice, "screen.gap", "Screen gap",
                 "Space between the two screens, in pixels of the Switch's screen.",
                 true, 0, {"0", "1", "8", "16", "32", "64", "90", "128"},
                 {"0 px", "1 px", "8 px", "16 px", "32 px", "64 px", "90 px", "128 px"}});
    s.push_back({S::ScreenSwap, C::Display, T::Toggle, "screen.swap", "Swap screens",
                 "Puts the bottom screen where the top screen would be, and the other way round.",
                 true, 0});
    s.push_back({S::AspectTop, C::Display, T::Choice, "screen.aspect_top", "Top screen shape",
                 "4:3 is the DS's own shape. 16:9 stretches the screen wider, for games that draw a "
                 "widescreen picture (with a widescreen patch or cheat).",
                 true, kAspect4x3, {"4:3", "16:9"}, {"4:3 (native)", "16:9"}});
    s.push_back({S::AspectBottom, C::Display, T::Choice, "screen.aspect_bottom", "Bottom screen shape",
                 "4:3 is the DS's own shape. 16:9 stretches the screen wider.",
                 true, kAspect4x3, {"4:3", "16:9"}, {"4:3 (native)", "16:9"}});
    s.push_back({S::IntegerScaling, C::Display, T::Toggle, "screen.integer_scaling", "Integer scaling",
                 "Scales the screens by whole steps only, so that every DS pixel is the same size. The "
                 "screens get smaller.",
                 true, 0});
    s.push_back({S::Filtering, C::Display, T::Choice, "screen.filter", "Filtering",
                 "Sharp keeps the DS's pixels crisp; Smooth blends them when the screens are scaled.",
                 true, kFilterNearest, {"nearest", "linear"}, {"Sharp", "Smooth"}});
    s.push_back({S::Renderer, C::Display, T::Choice, "renderer", "Renderer",
                 "What draws the DS's pictures. Software draws them on the CPU, as a DS does, and is the most "
                 "accurate. OpenGL draws them on the Switch's GPU and can draw the 3D at a higher resolution. "
                 "Changes from the next game you start.",
                 true, kRendererSoftware, {"software", "opengl"}, {"Software", "OpenGL"}});
    s.push_back({S::RenderScale, C::Display, T::Choice, "renderer.scale", "Internal resolution",
                 "How many times the DS's resolution the OpenGL renderer draws at. Higher looks sharper, costs "
                 "more GPU time and may show glitches in some games. 3\xC3\x97 about fills the handheld screen. "
                 "Changes from the next game you start.",
                 true, 0, {"1", "2", "3", "4"},
                 {"1\xC3\x97 (256\xC3\x97" "192)", "2\xC3\x97 (512\xC3\x97" "384)",
                  "3\xC3\x97 (768\xC3\x97" "576)", "4\xC3\x97 (1024\xC3\x97" "768)"}});
    s.push_back({S::BetterPolygons, C::Display, T::Toggle, "renderer.better_polygons", "Improved polygon splitting",
                 "Splits four-sided and larger polygons more carefully, which can reduce stretched textures, "
                 "at some cost in speed. Changes from the next game you start.",
                 true, 0});
    s.push_back({S::EdgeMarking, C::Display, T::Toggle, "renderer.edge_marking", "Outlines",
                 "Draws the outlines some games put around their characters and objects, as a DS does. When off, "
                 "the OpenGL renderer leaves them out. The software renderer always draws them. Changes from "
                 "the next game you start.",
                 true, 0});
    s.push_back({S::OutputResolution, C::Display, T::Choice, "output_resolution", "Output resolution",
                 "The size the Switch's screen is drawn at, in handheld and docked mode. 1080p is the handheld "
                 "screen's own resolution; 720p was the earlier size, kept for comparison. Takes effect the next "
                 "time melonDS NX2 starts.",
                 false, kOutput1080p, {"1080p", "720p"}, {"1080p", "720p"}});

    // ---------------------------------------------------------------- Audio
    s.push_back({S::AudioLatency, C::Audio, T::Choice, "audio.buffer", "Audio buffer",
                 "How much sound is kept queued ahead of the speaker. Less makes the sound follow the "
                 "game more closely; more leaves room for slow frames. Raise it if you hear crackling.",
                 false, 1, {"1024", "1536", "2048", "2560"}, {"21 ms", "32 ms", "43 ms", "53 ms"}});
    s.push_back({S::MicInput, C::Audio, T::Choice, "mic.input", "Microphone",
                 "What the DS's microphone hears. Switch microphone: the console's microphone, while a game "
                 "uses it. The Switch takes steady noise out of it, so a long blow fades at once: hold the "
                 "\"Blow into the mic\" hotkey for that. Blowing sound only: just the hotkey. Off: nothing.",
                 true, 0, {"switch", "blow", "off"}, {"Switch microphone", "Blowing sound only", "Off"}});

    // ---------------------------------------------------------------- Input
    s.push_back({S::FastForwardMode, C::Input, T::Choice, "fast_forward.mode", "Fast-forward",
                 "Hold: the game runs fast while you hold the fast-forward hotkey. Toggle: each press "
                 "turns it on or off. The sound skips while it runs fast.",
                 false, kFastForwardHold, {"hold", "toggle"}, {"Hold", "Toggle"}});
    s.push_back({S::FastForwardSpeed, C::Input, T::Choice, "fast_forward.speed", "Fast-forward speed",
                 "How many frames run for each one shown. Max runs as many as fit in the time of one "
                 "frame, which depends on the game.",
                 false, kFastForwardMax, {"2", "3", "4", "max"}, {"2\xC3\x97", "3\xC3\x97", "4\xC3\x97", "Max"}});
    s.push_back({S::Rumble, C::Input, T::Choice, "rumble", "Rumble Pak vibration",
                 "How strongly the controller vibrates for a game that uses the Rumble Pak (GBA slot in the "
                 "in-game menu).",
                 false, kRumbleStrong, {"off", "weak", "strong"}, {"Off", "Weak", "Strong"}});
    s.push_back({S::StickPointer, C::Input, T::Toggle, "pointer", "Right stick pointer",
                 "Moves a pointer over the DS's touch screen with the right stick. Press the stick in to touch, hold "
                 "it to drag. The pointer disappears after 3 seconds without use; a press then only shows it again. "
                 "When on, the stick does nothing else.",
                 true, 1});
    s.push_back({S::PointerSpeed, C::Input, T::Choice, "pointer.speed", "Pointer speed",
                 "How fast the pointer moves. With the stick pushed all the way it crosses the touch screen in 1, "
                 "0.7, 0.5 or 0.35 seconds; pushed less, it is much slower.",
                 false, 1, {"slow", "normal", "fast", "faster"}, {"Slow", "Normal", "Fast", "Very fast"}});
    s.push_back({S::PointerStyle, C::Input, T::Choice, "pointer.style", "Pointer style",
                 "What the pointer looks like. The inverting cross turns the colors below it into their "
                 "opposites; on a medium gray it is hard to see.",
                 false, 0, {"invert", "cross", "ring", "arrow", "crosshair"},
                 {"Inverting cross", "White cross", "Ring", "Arrow", "Crosshair"}});
    s.push_back({S::PointerSize, C::Input, T::Choice, "pointer.size", "Pointer size",
                 "The size of the pointer. It also grows and shrinks with the touch screen's picture.",
                 false, 0, {"1", "1.5", "2.5"}, {"1\xC3\x97", "1.5\xC3\x97", "2.5\xC3\x97"}});

    // ---------------------------------------------------------- Performance
    s.push_back({S::CpuClock, C::Performance, T::Choice, "cpu_clock", "CPU clock",
                 "Maximum raises the Switch's CPU clock to 1702 MHz while a game runs, which uses more "
                 "battery and makes the console warmer. With the JIT, games rarely need it.",
                 true, kClockSystem, {"system", "max"}, {"System", "Maximum"}});
    s.push_back({S::GpuClock, C::Performance, T::Choice, "gpu_clock", "GPU clock",
                 "Maximum raises the Switch's GPU clock to 1389 MHz while a game runs (the system runs it at "
                 "561 MHz in handheld mode). The OpenGL renderer draws on the GPU and may need it at higher "
                 "internal resolutions; the software renderer barely uses the GPU. Uses more battery and makes "
                 "the console warmer. Only while a charger is connected: on battery the maximum makes the "
                 "system run the CPU and the GPU at half speed, so the GPU then stays at the system clock.",
                 true, kClockSystem, {"system", "max"}, {"System", "Maximum"}});
    s.push_back({S::Overlay, C::Performance, T::Toggle, "overlay", "Performance overlay",
                 "Shows the frame rate and the average and longest frame time in the top-left corner during a "
                 "game. It is also under Display in the in-game menu.",
                 true, 0});
    s.push_back({S::OverlayDetails, C::Performance, T::Toggle, "overlay.details", "Detailed overlay",
                 "Shows everything measured in the performance overlay: the parts of a frame, threads, clocks, "
                 "battery, temperature and sound. With the Switch upright it stays in the space above the "
                 "screens and leaves out what does not fit.",
                 true, 0});
    s.push_back({S::FrameDelay, C::Performance, T::Choice, "frame_delay", "Frame delay",
                 "Reads your input as late as each frame allows, which shows it on screen a few "
                 "milliseconds sooner. Auto learns the time the frames leave free.",
                 false, kDelayAuto, {"auto", "off"}, {"Auto", "Off"}});
    s.push_back({S::Pacing, C::Performance, T::Choice, "pacing", "Pacing (advanced)",
                 "What sets the speed of the emulation. Vsync shows a frame at every refresh of the "
                 "screen and keeps the sound in step by its rate. The others are kept for comparison.",
                 false, 0, {"vsync_rate", "smooth", "old_audio", "vsync_only"},
                 {"Vsync", "Audio clock", "Audio buffers (old)", "Vsync, no audio"}});
    s.push_back({S::FrameQueue, C::Performance, T::Choice, "frame_queue", "Frame queue (advanced)",
                 "One frame waits for the GPU before each frame, so that what you see is about three "
                 "frames (50 ms) fresher than with the driver's own, deeper queue.",
                 false, 0, {"one_frame", "driver"}, {"One frame", "Driver"}});

    // ------------------------------------------------------------ Interface
    s.push_back({S::Language, C::Interface, T::Choice, "language", "Language",
                 "The language of the menus. System follows the console's language in System Settings "
                 "(English for a language not on this list).",
                 false, kLanguageSystem, {"system", "en", "ja", "fr", "de", "it", "es", "zh", "ko"},
                 // Each language by its own name (not translated: see Label).
                 {"System", "English", "\u65E5\u672C\u8A9E", "Fran\u00E7ais", "Deutsch", "Italiano",
                  "Espa\u00F1ol", "\u7B80\u4F53\u4E2D\u6587", "\uD55C\uAD6D\uC5B4"}});
    s.push_back({S::FileNames, C::Interface, T::Toggle, "library.file_names", "Show file names",
                 "Lists ROMs by file name instead of the title in their banner. The minus button "
                 "switches this in the list too.",
                 false, 0});
    s.push_back({S::ConfirmActions, C::Interface, T::Toggle, "menu.confirm_reset_close", "Ask before reset or close",
                 "Asks before Reset and Close game in the in-game menu. When off, they happen at once.",
                 false, 1});
    s.push_back({S::MenuSounds, C::Interface, T::Choice, "menu.sounds", "Menu sounds",
                 "A short click each time the cursor moves to another item in the menus, or a button does "
                 "something there. The console's volume applies to it too.",
                 false, 2, {"off", "quiet", "normal", "loud"}, {"Off", "Quiet", "Normal", "Loud"}});
    s.push_back({S::CheckUpdates, C::Interface, T::Toggle, "update.check", "Check for updates at start",
                 "Asks GitHub once at each start whether there is a new version of this app, and tells you. "
                 "Nothing is installed until you choose it: About > Check for updates.",
                 false, 1});

    // -------------------------------------------------- RetroAchievements
    s.push_back({S::Achievements, C::Achievements, T::Toggle, "retroachievements.enabled", "Achievements",
                 "Adds the achievements you unlock to your account. Only for the ROMs RetroAchievements knows, "
                 "and not in DSi mode.\n\n"
                 "It uses the casual mode, in which save states may be used. Your profile page there shows the "
                 "game you are playing.\n\nA game needs a connection only the first time you start it. What you "
                 "unlock without one is sent later.",
                 true, 1});
    s.push_back({S::AchievementProgress, C::Achievements, T::Toggle, "retroachievements.progress",
                 "Progress on screen",
                 "Shows in the lower right corner during a game how far an achievement has come, for a moment each "
                 "time that changes, and the pictures of the ones you are in the middle of and can still fail.",
                 true, 1});
    s.push_back({S::UnlockSound, C::Achievements, T::Choice, "retroachievements.sound", "Unlock sound",
                 "A short sound when an achievement is unlocked, over the game's sound. The console's volume "
                 "applies to it too.",
                 true, 2, {"off", "quiet", "normal", "loud"}, {"Off", "Quiet", "Normal", "Loud"}});

    std::sort(s.begin(), s.end(), [](const SettingDef& a, const SettingDef& b) { return a.Id < b.Id; });
    return s;
}

const std::vector<SettingDef>& Settings()
{
    static const std::vector<SettingDef> settings = MakeSettings();
    return settings;
}

const BindDef kBinds[] = {
    {Bind::DSA, "bind.a", "DS A", "", Button::A, false},
    {Bind::DSB, "bind.b", "DS B", "", Button::B, false},
    {Bind::DSSelect, "bind.select", "DS Select", "", Button::Minus, false},
    {Bind::DSStart, "bind.start", "DS Start", "", Button::Plus, false},
    {Bind::DSRight, "bind.right", "DS Right", "", Button::Right | Button::StickLRight, false},
    {Bind::DSLeft, "bind.left", "DS Left", "", Button::Left | Button::StickLLeft, false},
    {Bind::DSUp, "bind.up", "DS Up", "", Button::Up | Button::StickLUp, false},
    {Bind::DSDown, "bind.down", "DS Down", "", Button::Down | Button::StickLDown, false},
    {Bind::DSR, "bind.r", "DS R", "", Button::R, false},
    {Bind::DSL, "bind.l", "DS L", "", Button::L, false},
    {Bind::DSX, "bind.x", "DS X", "", Button::X, false},
    {Bind::DSY, "bind.y", "DS Y", "", Button::Y, false},
    {Bind::Menu, "hotkey.menu", "Menu",
     "Opens the menu during a game: save states, cheats, reset, this game's settings, and the way "
     "back to the list. The game waits while it is open.",
     Button::ZL | Button::ZR, true},
    {Bind::QuickSave, "hotkey.quick_save", "Quick save",
     "Saves the game's state to a quick slot in memory, to come back to with Quick load. The slot is "
     "lost when the game ends.",
     Button::ZL | Button::L, true},
    {Bind::QuickLoad, "hotkey.quick_load", "Quick load",
     "Goes back to the state of the last quick save.",
     Button::ZR | Button::R, true},
    {Bind::FastForward, "hotkey.fast_forward", "Fast-forward",
     "Runs the game faster, while held or until pressed again (Fast-forward above).",
     Button::ZR, true},
    {Bind::Mic, "hotkey.mic", "Blow into the mic",
     "Sends the sound of blowing to the DS's microphone while held, for games that ask you to blow or "
     "shout.",
     Button::StickL, true},
    {Bind::PointerTouch, "hotkey.pointer_touch", "Touch with the pointer",
     "Touches the DS's touch screen where the right stick's pointer is, while held. When the pointer is on, "
     "these buttons do nothing else.",
     Button::StickR, true},
    {Bind::SunUp, "hotkey.sun_up", "More sunlight",
     "With a solar sensor in the GBA slot (Boktai): one step more light on the sensor. The in-game menu "
     "sets it too.",
     0, true},
    {Bind::SunDown, "hotkey.sun_down", "Less sunlight",
     "With a solar sensor in the GBA slot: one step less light on the sensor.",
     0, true},
    {Bind::GuitarGreen, "bind.guitar_green", "Guitar Grip green",
     "The buttons used while the Guitar Grip is in the GBA slot (Guitar Hero: On Tour). Meanwhile they do "
     "nothing else. You can set several buttons: any one of them works.",
     Button::Left, false},
    {Bind::GuitarRed, "bind.guitar_red", "Guitar Grip red", "", Button::Up, false},
    {Bind::GuitarYellow, "bind.guitar_yellow", "Guitar Grip yellow", "", Button::Right, false},
    {Bind::GuitarBlue, "bind.guitar_blue", "Guitar Grip blue", "", Button::Down, false},
};
static_assert(sizeof(kBinds) / sizeof(kBinds[0]) == (size_t)Bind::Count, "a BindDef per Bind");

struct ButtonName
{
    u64 Bit;
    const char* Text;  // config.ini
    const char* Label; // shown
};
const ButtonName kButtonNames[] = {
    // Modifiers first: "ZL + L".
    {Button::ZL, "ZL", "ZL"}, {Button::ZR, "ZR", "ZR"}, {Button::L, "L", "L"}, {Button::R, "R", "R"},
    {Button::A, "A", "A"}, {Button::B, "B", "B"}, {Button::X, "X", "X"}, {Button::Y, "Y", "Y"},
    {Button::Plus, "Plus", "+"}, {Button::Minus, "Minus", "\xE2\x88\x92"},
    // Pressing a stick in: "L3"/"R3" is on no Switch button, so in words.
    {Button::StickL, "LStick", "L Stick Click"}, {Button::StickR, "RStick", "R Stick Click"},
    {Button::Up, "Up", "Up"}, {Button::Down, "Down", "Down"}, {Button::Left, "Left", "Left"}, {Button::Right, "Right", "Right"},
    {Button::StickLUp, "LStickUp", "LS Up"}, {Button::StickLDown, "LStickDown", "LS Down"},
    {Button::StickLLeft, "LStickLeft", "LS Left"}, {Button::StickLRight, "LStickRight", "LS Right"},
    {Button::StickRUp, "RStickUp", "RS Up"}, {Button::StickRDown, "RStickDown", "RS Down"},
    {Button::StickRLeft, "RStickLeft", "RS Left"}, {Button::StickRRight, "RStickRight", "RS Right"},
    {Button::LeftSL, "LeftSL", "Left SL"}, {Button::LeftSR, "LeftSR", "Left SR"},
    {Button::RightSL, "RightSL", "Right SL"}, {Button::RightSR, "RightSR", "Right SR"},
};

const BindDef* FindBindByKey(const std::string& key)
{
    for (const BindDef& b : kBinds)
        if (key == b.Key)
            return &b;
    return nullptr;
}

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a]))
        a++;
    while (b > a && isspace((unsigned char)s[b - 1]))
        b--;
    return s.substr(a, b - a);
}

const SettingDef* FindByKey(const std::string& key)
{
    for (const SettingDef& d : Settings())
        if (key == d.Key)
            return &d;
    return nullptr;
}

bool ParseValue(const SettingDef& d, const std::string& text, int& out)
{
    switch (d.Type)
    {
    case SettingType::Toggle:
        if (!strcasecmp(text.c_str(), "on") || !strcasecmp(text.c_str(), "true") || text == "1")
            out = 1;
        else if (!strcasecmp(text.c_str(), "off") || !strcasecmp(text.c_str(), "false") || text == "0")
            out = 0;
        else
            return false;
        return true;
    case SettingType::Choice:
        for (size_t i = 0; i < d.Values.size(); i++)
        {
            if (!strcasecmp(text.c_str(), d.Values[i]))
            {
                out = (int)i;
                return true;
            }
        }
        return false;
    case SettingType::Date:
    {
        int month = 0, day = 0;
        if (strcasecmp(text.c_str(), "auto") != 0 && sscanf(text.c_str(), "%d-%d", &month, &day) != 2)
            return false;
        out = d.Clamp(month * 100 + day);
        return true;
    }
    case SettingType::Number:
    {
        char* end = nullptr;
        const long v = strtol(text.c_str(), &end, 10);
        if (end == text.c_str() || *end)
            return false;
        out = d.Clamp((int)v);
        return true;
    }
    }
    return false;
}

std::string FormatValue(const SettingDef& d, int value)
{
    switch (d.Type)
    {
    case SettingType::Toggle: return value ? "on" : "off";
    case SettingType::Choice: return d.Values[d.Clamp(value)];
    case SettingType::Number: return std::to_string(d.Clamp(value));
    case SettingType::Date:
        value = d.Clamp(value);
        return value ? std::to_string(value / 100) + "-" + std::to_string(value % 100) : "auto";
    }
    return "";
}

}

static constexpr u32 Rgb(u32 r, u32 g, u32 b)
{
    return 0xFF000000 | r << 16 | g << 8 | b;
}

// The colors of the DS's own settings, as in the Qt frontend (but the last
// one, whose blue is 246 there: no color a DS can show, 146 is).
const u32 kUserColor[kUserColors] = {
    Rgb(97, 130, 154), Rgb(186, 73, 0),   Rgb(251, 0, 24),   Rgb(251, 138, 251),
    Rgb(251, 146, 0),  Rgb(243, 227, 0),  Rgb(170, 251, 0),  Rgb(0, 251, 0),
    Rgb(0, 162, 56),   Rgb(73, 219, 138), Rgb(48, 186, 243), Rgb(0, 89, 243),
    Rgb(0, 0, 146),    Rgb(138, 0, 211),  Rgb(211, 0, 235),  Rgb(251, 0, 146),
};

const char* CategoryName(SettingCategory category)
{
    switch (category)
    {
    case SettingCategory::Emulation: return T("Emulation");
    case SettingCategory::Display: return T("Display");
    case SettingCategory::Audio: return T("Audio");
    case SettingCategory::Input: return T("Input");
    case SettingCategory::Performance: return T("Performance");
    case SettingCategory::Interface: return T("Interface");
    case SettingCategory::Achievements: return "RetroAchievements";
    default: return "?";
    }
}

const char* CategoryHelp(SettingCategory category)
{
    switch (category)
    {
    case SettingCategory::Emulation: return T("Console, BIOS, JIT recompiler, cheats, GBA slot");
    case SettingCategory::Display: return T("Screen layout, rotation, scaling, renderer");
    case SettingCategory::Audio: return T("Sound buffer, microphone");
    case SettingCategory::Input: return T("Buttons, hotkeys, fast-forward");
    case SettingCategory::Performance: return T("CPU and GPU clock, overlay, latency");
    case SettingCategory::Interface: return T("Language, how the game list looks, confirmations");
    case SettingCategory::Achievements: return T("Account, achievements in your games");
    default: return "";
    }
}

int SettingDef::Clamp(int value) const
{
    switch (Type)
    {
    case SettingType::Toggle: return value ? 1 : 0;
    case SettingType::Choice: return std::clamp(value, 0, (int)Values.size() - 1);
    case SettingType::Number: return std::clamp(value, Min, Max);
    case SettingType::Date:
    {
        const int days = DaysOfMonth(value / 100);
        return value < 0 || !days || value % 100 < 1 ? 0 : value / 100 * 100 + std::min(value % 100, days);
    }
    }
    return value;
}

std::string SettingDef::Label(int value) const
{
    switch (Type)
    {
    case SettingType::Toggle: return T(value ? "On" : "Off");
    case SettingType::Choice:
        // The languages go by their own names; only System and Auto are
        // translated.
        if ((Id == SettingId::Language || Id == SettingId::UserLanguage) && Clamp(value) != 0)
            return Labels[Clamp(value)];
        return T(Labels[Clamp(value)]);
    case SettingType::Number: return std::to_string(Clamp(value));
    case SettingType::Date:
        value = Clamp(value);
        return value ? FormatMonthDay(value / 100, value % 100) : T("Default");
    }
    return "";
}

const SettingDef& Setting(SettingId id)
{
    return Settings()[(size_t)id];
}

bool AppliesAtNextStart(SettingId id)
{
    switch (id)
    {
    case SettingId::Renderer:
    case SettingId::RenderScale:
    case SettingId::BetterPolygons:
    case SettingId::EdgeMarking:
        return true;
    case SettingId::Cheats:
    case SettingId::Resume:
        return false;
    default:
        return Setting(id).Category == SettingCategory::Emulation;
    }
}

const BindDef& Binding(Bind id)
{
    return kBinds[(size_t)id];
}

const std::vector<Bind>& BindingRows()
{
    static const std::vector<Bind> rows = {
        Bind::Menu, Bind::QuickSave, Bind::QuickLoad, Bind::FastForward, Bind::Mic, Bind::PointerTouch,
        Bind::DSA, Bind::DSB, Bind::DSX, Bind::DSY, Bind::DSL, Bind::DSR, Bind::DSStart, Bind::DSSelect,
        Bind::DSUp, Bind::DSDown, Bind::DSLeft, Bind::DSRight,
        Bind::SunUp, Bind::SunDown, Bind::GuitarGreen, Bind::GuitarRed, Bind::GuitarYellow, Bind::GuitarBlue,
    };
    return rows;
}

BindValues WithPointer(BindValues binds, bool pointer)
{
    u64& touch = binds[(size_t)Bind::PointerTouch];
    if (!pointer)
    {
        touch = 0;
        return binds;
    }
    constexpr u64 kStick = Button::StickRLeft | Button::StickRUp | Button::StickRRight | Button::StickRDown;
    for (const BindDef& b : kBinds)
    {
        u64& mask = binds[(size_t)b.Id];
        if (b.Id == Bind::PointerTouch)
            continue;
        if (!b.Hotkey)
            mask &= ~(kStick | touch); // any one of its buttons works: the others stay
        else if ((mask & kStick) || mask == touch)
            mask = 0;
    }
    return binds;
}

std::string ButtonsLabel(u64 buttons, bool together)
{
    std::string out;
    for (const ButtonName& b : kButtonNames)
    {
        if (!(buttons & b.Bit))
            continue;
        if (!out.empty())
            out += together ? " + " : " / ";
        out += T(b.Label);
    }
    return out.empty() ? T("None") : out;
}

std::string ButtonsToText(u64 buttons)
{
    std::string out;
    for (const ButtonName& b : kButtonNames)
    {
        if (!(buttons & b.Bit))
            continue;
        if (!out.empty())
            out += "+";
        out += b.Text;
    }
    return out.empty() ? "none" : out;
}

bool ButtonsFromText(const std::string& raw, u64& buttons)
{
    const std::string text = Trim(raw);
    buttons = 0;
    if (!strcasecmp(text.c_str(), "none") || text.empty())
        return true;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t plus = text.find('+', start);
        if (plus == std::string::npos)
            plus = text.size();
        const std::string name = Trim(text.substr(start, plus - start));
        bool found = false;
        for (const ButtonName& b : kButtonNames)
        {
            if (!strcasecmp(name.c_str(), b.Text))
            {
                buttons |= b.Bit;
                found = true;
                break;
            }
        }
        if (!found)
            return false;
        start = plus + 1;
    }
    return true;
}

int ScreenGapPixels(int choice)
{
    return kGapPixels[std::clamp(choice, 0, (int)(sizeof(kGapPixels) / sizeof(kGapPixels[0])) - 1)];
}

BindValues Config::DefaultBinds()
{
    BindValues v {};
    for (const BindDef& b : kBinds)
        v[(size_t)b.Id] = b.Default;
    return v;
}

void Config::SetBind(Bind id, u64 buttons)
{
    buttons &= Button::All;
    if (!buttons && !BindClearable(id))
        return;
    if (Binds[(size_t)id] != buttons)
    {
        Binds[(size_t)id] = buttons;
        Changed = true;
    }
}

BindValues Config::EffectiveBinds(const std::string& game) const
{
    BindValues v = Binds;
    if (game.empty())
        return v;
    if (auto it = Games.find(game); it != Games.end())
        for (const auto& [id, buttons] : it->second.Binds)
            v[(size_t)id] = buttons;
    return v;
}

bool Config::OverridesBind(Bind id, const std::string& game) const
{
    auto it = game.empty() ? Games.end() : Games.find(game);
    return it != Games.end() && it->second.Binds.count(id);
}

bool Config::OverridesBinds(const std::string& game) const
{
    auto it = game.empty() ? Games.end() : Games.find(game);
    return it != Games.end() && !it->second.Binds.empty();
}

void Config::SetGameBind(Bind id, const std::string& game, u64 buttons)
{
    if (game.empty() || !BindPerGame(id))
    {
        SetBind(id, buttons);
        return;
    }
    buttons &= Button::All;
    if (!buttons && !BindClearable(id))
        return;
    auto& binds = Games[game].Binds;
    auto it = binds.find(id);
    if (it == binds.end() || it->second != buttons)
    {
        binds[id] = buttons;
        Changed = true;
    }
}

void Config::ClearGameBind(Bind id, const std::string& game)
{
    auto it = Games.find(game);
    if (it != Games.end() && it->second.Binds.erase(id))
        Changed = true;
}

SettingValues Config::Defaults()
{
    SettingValues v {};
    for (const SettingDef& d : Settings())
        v[(size_t)d.Id] = d.Default;
    return v;
}

void Config::ParseLine(Section& section, const std::string& key, const std::string& value, int line)
{
    const SettingDef* d = FindByKey(key);
    int v = 0;
    if (const BindDef* b = d ? nullptr : FindBindByKey(key))
    {
        const bool global = &section == &GlobalSection;
        u64 buttons = 0;
        if (!ButtonsFromText(value, buttons))
            LogPrint("config: line %d: \"%s\" is not a list of buttons for %s; using %s\n",
                     line, value.c_str(), key.c_str(), global ? "the default" : "the one for all games");
        else if (!(buttons & Button::All) && !BindClearable(b->Id))
            LogPrint("config: line %d: %s cannot be without buttons; using %s\n",
                     line, key.c_str(), global ? "the default" : "the one for all games");
        else if (global)
            Binds[(size_t)b->Id] = buttons & Button::All;
        else if (BindPerGame(b->Id))
            section.Binds[b->Id] = buttons & Button::All;
        return;
    }
    if (key == kOldRotationKey)
    {
        OldFile = true;
        static const char* const kOld[] = {"0", "90", "180", "270"};
        for (int i = 0; i < 4; i++)
            if (value == kOld[i])
                section.OldRotation = i;
        return;
    }
    if (!d)
    {
        section.Extra.push_back({key, value});
        return;
    }
    // The two names of 2.0 and before for "stacked".
    if (d->Id == SettingId::ScreenLayout &&
        (!strcasecmp(value.c_str(), "natural") || !strcasecmp(value.c_str(), "vertical")))
    {
        section.Values[d->Id] = kLayoutStacked;
        return;
    }
    if (!ParseValue(*d, value, v))
    {
        LogPrint("config: line %d: \"%s\" is not a value of %s; using the default\n",
            line, value.c_str(), key.c_str());
        return;
    }
    section.Values[d->Id] = v;
}

void Config::MoveOldRotation()
{
    const int globalRotation = std::max(GlobalSection.OldRotation, 0);
    auto move = [&](const std::string& game, Section& s) {
        const bool global = game.empty();
        const int rotation = s.OldRotation;
        s.OldRotation = -1;
        if (rotation < 0)
            return;
        s.Values[SettingId::SwitchPosition] = ChoiceOfTurns(rotation);
        // What was turned by hand stays so: also where the Switch is held
        // in landscape for a game played sideways, or on a turned monitor.
        if (rotation > 0 && (global || globalRotation == 0))
            s.Values[SettingId::AutoRotate] = 0;
        // For the notice: turned here, or back to 0 for this game.
        if (rotation > 0 || (!global && globalRotation))
            Moved.push_back({game, rotation * 90, ChoiceOfTurns(rotation)});
    };
    move("", GlobalSection);
    for (auto& [name, section] : Games)
        move(name, section);
    if (OldFile)
    {
        LogPrint("config: the screen rotation of 2.0 and before is now the Switch position\n");
        Changed = true;
    }
}

void Config::KeepRightStick()
{
    if (GlobalSection.Values.count(SettingId::StickPointer)) // written by every version that has it
        return;
    auto loses = [](const BindValues& binds) { return WithPointer(binds, true) != binds; };
    auto off = [&](const std::string& name, Section& s) {
        s.Values[SettingId::StickPointer] = 0;
        LogPrint("config: the right stick has other buttons in [%s]: its pointer is off there\n", name.c_str());
        Changed = true;
    };
    if (loses(Binds))
    {
        off("global", GlobalSection);
        return;
    }
    for (auto& [name, section] : Games)
        if (!section.Values.count(SettingId::StickPointer) && loses(EffectiveBinds(name)))
            off(name, section);
}

void Config::Load()
{
    Global = Defaults();
    Binds = DefaultBinds();
    GlobalSection = Section();
    Games.clear();
    Others.clear();
    Moved.clear();
    OldFile = false;
    Changed = false;

    // A crash between removing config.ini and renaming the new file into
    // its place leaves only the new one.
    std::string path = DataPath(kFileName);
    FILE* f = fopen(path.c_str(), "r");
    if (!f)
    {
        path = DataPath(kTempName);
        f = fopen(path.c_str(), "r");
        if (f)
            Changed = true;
    }
    if (!f)
    {
        LogPrint("config: no %s yet, using the defaults\n", kFileName);
        return;
    }

    Section* current = &GlobalSection;
    std::string currentName = "global";
    char buf[1024];
    int line = 0;
    while (fgets(buf, sizeof(buf), f))
    {
        line++;
        const std::string text = Trim(buf);
        if (text.empty() || text[0] == '#' || text[0] == ';')
            continue;
        if (text.front() == '[' && text.back() == ']')
        {
            currentName = Trim(text.substr(1, text.size() - 2));
            if (currentName == "global")
                current = &GlobalSection;
            else if (!currentName.compare(0, 5, "game:") || !currentName.compare(0, 5, "file:"))
                current = &Games[currentName];
            else
            {
                Others.push_back({currentName, Section()});
                current = &Others.back().second;
            }
            continue;
        }
        const size_t eq = text.find('=');
        if (eq == std::string::npos)
        {
            LogPrint("config: line %d is not \"key = value\"; skipped\n", line);
            continue;
        }
        ParseLine(*current, Trim(text.substr(0, eq)), Trim(text.substr(eq + 1)), line);
    }
    fclose(f);

    MoveOldRotation();
    KeepRightStick();
    for (const auto& [id, value] : GlobalSection.Values)
        if (AllowedForAllGames(id, value))
            Global[(size_t)id] = value;
    GlobalSection.Values.clear();
    // Overrides of settings that are not per game are dropped.
    for (auto& [name, section] : Games)
        for (auto it = section.Values.begin(); it != section.Values.end();)
            it = Setting(it->first).PerGame ? std::next(it) : section.Values.erase(it);

    LogPrint("config: loaded %s (%zu games with their own settings)\n", path.c_str(), Games.size());
}

void Config::WriteSection(FILE* f, const Section& section, bool all) const
{
    for (const SettingDef& d : Settings())
    {
        if (all)
            fprintf(f, "%s = %s\n", d.Key, FormatValue(d, Global[(size_t)d.Id]).c_str());
        else if (auto it = section.Values.find(d.Id); it != section.Values.end())
            fprintf(f, "%s = %s\n", d.Key, FormatValue(d, it->second).c_str());
    }
    for (const BindDef& b : kBinds)
    {
        if (all)
            fprintf(f, "%s = %s\n", b.Key, ButtonsToText(Binds[(size_t)b.Id]).c_str());
        else if (auto it = section.Binds.find(b.Id); it != section.Binds.end())
            fprintf(f, "%s = %s\n", b.Key, ButtonsToText(it->second).c_str());
    }
    for (const auto& [key, value] : section.Extra)
        fprintf(f, "%s = %s\n", key.c_str(), value.c_str());
}

std::string Config::SectionExtra(const Section& section, const std::string& key)
{
    for (const auto& [k, value] : section.Extra)
        if (k == key)
            return value;
    return "";
}

bool Config::SetSectionExtra(Section& section, const std::string& key, const std::string& value)
{
    for (auto it = section.Extra.begin(); it != section.Extra.end(); ++it)
    {
        if (it->first != key)
            continue;
        if (value.empty())
        {
            section.Extra.erase(it);
            return true;
        }
        if (it->second == value)
            return false;
        it->second = value;
        return true;
    }
    if (value.empty())
        return false;
    section.Extra.push_back({key, value});
    return true;
}

std::string Config::Extra(const std::string& key) const
{
    return SectionExtra(GlobalSection, key);
}

void Config::SetExtra(const std::string& key, const std::string& value)
{
    // An empty value is kept as a line here (wifi.mac_override = ...).
    for (auto& [k, v] : GlobalSection.Extra)
        if (k == key)
        {
            if (v != value)
            {
                v = value;
                Changed = true;
            }
            return;
        }
    GlobalSection.Extra.push_back({key, value});
    Changed = true;
}

std::string Config::UserText(UserTextId id) const
{
    return SectionExtra(GlobalSection, kUserTextKeys[(int)id]);
}

void Config::SetUserText(UserTextId id, const std::string& text)
{
    if (SetSectionExtra(GlobalSection, kUserTextKeys[(int)id], Trim(text)))
        Changed = true;
}

std::string Config::GbaRom(const std::string& game) const
{
    auto it = Games.find(game);
    return it != Games.end() ? SectionExtra(it->second, kGbaRomKey) : "";
}

void Config::SetGbaRom(const std::string& game, const std::string& path)
{
    if (!game.empty() && SetSectionExtra(Games[game], kGbaRomKey, path))
        Changed = true;
}

bool Config::Save()
{
    if (!Changed)
        return true;

    MakeDirs(kDataDir);
    const std::string temp = DataPath(kTempName);
    const std::string path = DataPath(kFileName);
    FILE* f = fopen(temp.c_str(), "w");
    if (!f)
    {
        LogPrint("config: cannot write %s\n", temp.c_str());
        return false;
    }

    fprintf(f, "# melonDS NX2 settings. The app rewrites this file; comments are not kept.\n");
    fprintf(f, "[global]\n");
    WriteSection(f, GlobalSection, true);
    for (const auto& [name, section] : Games)
    {
        if (section.Values.empty() && section.Binds.empty() && section.Extra.empty())
            continue;
        fprintf(f, "\n[%s]\n", name.c_str());
        WriteSection(f, section, false);
    }
    for (const auto& [name, section] : Others)
    {
        fprintf(f, "\n[%s]\n", name.c_str());
        WriteSection(f, section, false);
    }

    bool ok = fflush(f) == 0 && !ferror(f);
    fsync(fileno(f)); // to the card before the rename; its result does not matter
    ok = fclose(f) == 0 && ok;
    if (!ok)
    {
        LogPrint("config: writing %s failed\n", temp.c_str());
        remove(temp.c_str());
        return false;
    }

    // The SD card's file system does not replace on rename.
    remove(path.c_str());
    if (rename(temp.c_str(), path.c_str()) != 0)
    {
        LogPrint("config: cannot rename %s to %s\n", temp.c_str(), path.c_str());
        return false;
    }
    Changed = false;
    LogPrint("config: saved\n");
    return true;
}

void Config::Set(SettingId id, int value)
{
    value = Setting(id).Clamp(value);
    if (!AllowedForAllGames(id, value))
        return;
    if (Global[(size_t)id] != value)
    {
        Global[(size_t)id] = value;
        Changed = true;
    }
}

SettingValues Config::Effective(const std::string& game) const
{
    SettingValues v = Global;
    if (game.empty())
        return v;
    if (auto it = Games.find(game); it != Games.end())
        for (const auto& [id, value] : it->second.Values)
            v[(size_t)id] = value;
    return v;
}

int Config::Get(SettingId id, const std::string& game) const
{
    if (!game.empty())
        if (auto it = Games.find(game); it != Games.end())
            if (auto v = it->second.Values.find(id); v != it->second.Values.end())
                return v->second;
    return Global[(size_t)id];
}

bool Config::Overrides(SettingId id, const std::string& game) const
{
    if (game.empty())
        return false;
    auto it = Games.find(game);
    return it != Games.end() && it->second.Values.count(id);
}

void Config::SetGame(SettingId id, const std::string& game, int value)
{
    if (game.empty() || !Setting(id).PerGame)
    {
        Set(id, value);
        return;
    }
    value = Setting(id).Clamp(value);
    auto& values = Games[game].Values;
    auto it = values.find(id);
    if (it == values.end() || it->second != value)
    {
        values[id] = value;
        Changed = true;
    }
}

void Config::ClearGame(SettingId id, const std::string& game)
{
    auto it = Games.find(game);
    if (it != Games.end() && it->second.Values.erase(id))
        Changed = true;
    // The game's GBA ROM goes with its own GbaSlot.
    if (it != Games.end() && id == SettingId::GbaSlot && SetSectionExtra(it->second, kGbaRomKey, ""))
        Changed = true;
}

void Config::ClearGame(const std::string& game)
{
    auto it = Games.find(game);
    if (it != Games.end() && (!it->second.Values.empty() || !it->second.Binds.empty()))
    {
        it->second.Values.clear();
        it->second.Binds.clear();
        Changed = true;
    }
    if (it != Games.end() && SetSectionExtra(it->second, kGbaRomKey, ""))
        Changed = true;
}

bool Config::HasGame(const std::string& game) const
{
    auto it = Games.find(game);
    return it != Games.end() && (!it->second.Values.empty() || !it->second.Binds.empty());
}

bool Config::CanReset(SettingCategory category, const std::string& game) const
{
    for (const SettingDef& d : Settings())
        if (d.Category == category && (game.empty() ? Get(d.Id) != d.Default : Overrides(d.Id, game)))
            return true;
    if (category == SettingCategory::Input)
        for (const BindDef& b : kBinds)
            if (game.empty() ? GetBind(b.Id) != b.Default : OverridesBind(b.Id, game))
                return true;
    if (category == SettingCategory::Emulation && game.empty())
        return !UserText(UserTextId::Name).empty() || !UserText(UserTextId::Message).empty();
    return false;
}

void Config::Reset(SettingCategory category, const std::string& game)
{
    for (const SettingDef& d : Settings())
    {
        if (d.Category != category)
            continue;
        if (game.empty())
            Reset(d.Id);
        else
            ClearGame(d.Id, game);
    }
    if (category == SettingCategory::Emulation && game.empty())
    {
        SetUserText(UserTextId::Name, "");
        SetUserText(UserTextId::Message, "");
    }
    if (category != SettingCategory::Input)
        return;
    for (const BindDef& b : kBinds)
    {
        if (game.empty())
            ResetBind(b.Id);
        else
            ClearGameBind(b.Id, game);
    }
}

std::string Config::GameKey(const char* gameCode, const std::string& romPath)
{
    bool proper = gameCode != nullptr;
    for (int i = 0; proper && i < 4; i++)
        proper = isalnum((unsigned char)gameCode[i]) != 0;
    if (proper)
        return "game:" + std::string(gameCode, 4);
    return "file:" + FileNameOf(romPath);
}

std::string Config::GameKeyForROM(const std::string& romPath)
{
    char code[4] = {};
    bool ok = false;
    std::string zipPath, inner;
    if (Archive::Split(romPath, zipPath, inner))
    {
        Archive::Zip zip;
        ok = zip.Open(zipPath) && zip.ReadAt(inner, 0x0C, code, 4) == 4;
    }
    else if (FILE* f = fopen(romPath.c_str(), "rb"))
    {
        ok = fseek(f, 0x0C, SEEK_SET) == 0 && fread(code, 1, 4, f) == 4;
        fclose(f);
    }
    return GameKey(ok ? code : nullptr, romPath);
}

}

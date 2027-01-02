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

// melonDS for Nintendo Switch 2 (ounce-devkit). The main thread runs the
// ROM list or the emulator, one frame per loop; audio has its own thread.

#include <algorithm>
#include <memory>
#include <stdio.h>
#include <string.h>
#include <string>

#include <arpa/inet.h>
#include <sys/iosupport.h>
#include <switch.h>

#include "MPInterface.h"
#include "NDS.h"
#include "Platform.h"
#include "WMService.h"
#include "version.h"

#include "Achievements.h"
#include "Archive.h"
#include "Audio.h"
#include "Canvas.h"
#include "Clock.h"
#include "Config.h"
#include "Controls.h"
#include "Display.h"
#include "Emulator.h"
#include "FrameDelay.h"
#include "GameMenu.h"
#include "GbaAuto.h"
#include "GbaPicker.h"
#include "Input.h"
#include "Keyboard.h"
#include "Lang.h"
#include "Library.h"
#include "Log.h"
#include "MicProbe.h"
#include "Motion.h"
#include "NetProbe.h"
#include "OnlineProbe.h"
#include "Network.h"
#include "Perf.h"
#include "PlayTime.h"
#include "ProgressTags.h"
#include "Power.h"
#include "ReleaseFeed.h"
#include "Resume.h"
#include "RomInfo.h"
#include "Rumble.h"
#include "SaveStates.h"
#include "SettingsUi.h"
#include "Theme.h"
#include "Tilt.h"
#include "TouchPointer.h"
#include "UiFont.h"
#include "UiRender.h"
#include "UiSound.h"
#include "UnlockCard.h"
#include "UpdateNotice.h"
#include "Updater.h"
#include "UsbLink.h"
#include "UsbPlay.h"
#include "Util.h"
#include "Video.h"
#include "WirelessPace.h"
#include "View.h"

using namespace Switch2;

namespace
{

// Fast-forward at Max speed runs frames until this much time has passed,
// then shows the last one: about one screen refresh, so that the screen
// keeps showing frames while the emulation runs as fast as the CPU can.
constexpr u64 kFastForwardBudgetUS = 15000;
// How long a message stays up, and how long it fades.
constexpr u64 kToastMS = 1800;
constexpr u64 kAchievementToastMS = 4000;
constexpr u64 kUnlockToastMS = 6000; // its picture may take a second or two to come
constexpr u64 kSaveToastMS = 4000; // a save that could not be written
constexpr u64 kPlaceToastMS = 4000; // where the game goes on, or why it does not
constexpr u64 kToastFadeMS = 300;
// The speed shown during fast-forward: measured over the last two of these
// steps, so that the number follows the game but can still be read.
constexpr u64 kSpeedStepUS = 250000;
// A game that started over and is closed within this many of its frames (half a
// minute) leaves the place that was kept before: it has only just begun.
constexpr u64 kPlaceFrames = 30 * 60;
// The play time is also written when the in-game menu opens after this many
// seconds of play.
constexpr u64 kPlayTimeSaveS = 5 * 60;
// The game list has been up for this many frames: the version that was just
// installed works (Updater::MenuReached).
constexpr int kMenuWorksFrames = 120;

// How the emulation loop is paced; the other three are kept for comparison
// (Settings > Performance > Pacing). The swap interval is 1 in all of them.
// The order is that of the Pacing setting's choices (Config.cpp).
enum class Pacing
{
    Vsync,     // show the frame (vsync paces), keep the sound in step by its rate (Audio::Regulate)
    Smooth,    // emulate, wait for the audio clock (Audio::Pace), then show the frame
    OldAudio,  // the earlier default: show the frame, then wait for audout's bursts (Audio::SyncWait)
    VsyncOnly, // show the frame, no audio wait: does vsync alone hold frames to the screen?
    Count,
};

const char* PacingName(Pacing pacing)
{
    switch (pacing)
    {
    case Pacing::Vsync: return "vsync rate";
    case Pacing::Smooth: return "smooth";
    case Pacing::OldAudio: return "old audio";
    case Pacing::VsyncOnly: return "vsync only";
    default: return "?";
    }
}

// The settings as the parts of the frontend take them.
BootOptions BootFrom(const SettingValues& v)
{
    auto get = [&](SettingId id) { return v[(size_t)id]; };
    BootOptions o;
    o.DSi = get(SettingId::Console) == kConsoleDSi;
    o.DirectBoot = get(SettingId::DirectBoot) != 0;
    o.JIT = get(SettingId::JIT) != 0;
    o.JITBlockSize = get(SettingId::JITBlockSize);
    o.JITBranch = get(SettingId::JITBranch) != 0;
    o.JITLiteral = get(SettingId::JITLiteral) != 0;
    switch (get(SettingId::Renderer))
    {
    case kRendererOpenGL: o.Renderer = RendererKind::OpenGL; break;
    default: o.Renderer = RendererKind::Software; break;
    }
    o.RenderScale = std::clamp(get(SettingId::RenderScale) + 1, 1, kMaxRenderScale);
    o.BetterPolygons = get(SettingId::BetterPolygons) != 0;
    o.EdgeMarking = get(SettingId::EdgeMarking) != 0;
    return o;
}

// What goes into the GBA slot for a game (empty key: all games).
GbaSlotOptions GbaFor(const Config& config, const std::string& game)
{
    GbaSlotOptions gba;
    gba.Kind = config.Get(SettingId::GbaSlot, game);
    if (gba.Kind == kGbaAuto)
    {
        gba.Kind = AutoGbaAddon(game);
        LogPrint("gba: auto for %s: %s\n", game.empty() ? "the firmware" : game.c_str(),
                 Setting(SettingId::GbaSlot).Labels[gba.Kind]);
    }
    if (gba.Kind == kGbaGame)
        gba.RomPath = config.GbaRom(game);
    return gba;
}

// The Wi-Fi part of BootOptions, from [global] (ensured by EnsureWifiMac).
BootOptions WithWifi(BootOptions o, const Config& config)
{
    Network::ParseMac(config.Extra("wifi.mac"), o.Mac);
    o.DumpMac = config.Extra("wifi.dump_mac") == "on";
    return o;
}

// The DS's user in BootOptions, for a game (empty key: all games).
BootOptions WithUser(BootOptions o, const Config& config, const std::string& game)
{
    const int language = config.Get(SettingId::UserLanguage, game);
    const int birthday = config.Get(SettingId::UserBirthday);
    o.User.Language = language - 1; // Auto is before Firmware::Language's
    // Those of the menus', in the order of Switch2::Language. For Chinese and
    // Korean English: few games know the two, and the firmware would be
    // another console's with them (which the core's Wifi also looks at).
    static const int kOfMenus[] = {1, 0, 2, 3, 4, 5, 1, 1};
    static_assert(std::size(kOfMenus) == (size_t)Language::Count, "a DS language for each of the menus'");
    o.User.BuiltInLanguage = kOfMenus[(int)UiLanguage()];
    o.User.Color = config.Get(SettingId::UserColor) - 1;
    o.User.Month = birthday / 100;
    o.User.Day = birthday % 100;
    o.User.Name = config.UserText(Config::UserTextId::Name);
    o.User.Message = config.UserText(Config::UserTextId::Message);
    return o;
}

// The emulated DS's MAC address: made once per console and kept in config.ini
// (wifi.mac), so that two consoles never share one.
void EnsureWifiMac(Config& config)
{
    std::array<u8, 6> mac;
    if (Network::ParseMac(config.Extra("wifi.mac"), mac))
        return;
    mac = Network::NewMac();
    config.SetExtra("wifi.mac", Network::MacText(mac));
    config.Save();
    LogPrint("wifi: new MAC address %s for this console (config wifi.mac)\n", Network::MacText(mac).c_str());
}

// With the screens turned and Turn buttons too on, the D-pad and A, B, X, Y
// turn with them: kSource[rotation][key] is the key whose button now presses
// it, for pictures turned that many quarter turns clockwise on the Switch's
// screen (at 270 degrees the DS's up is the Switch's left, so Left presses
// Up). keys is active-low, in melonDS's order (bit 0 = A, 1 = B, 4 = Right,
// 5 = Left, 6 = Up, 7 = Down, 10 = X, 11 = Y).
u32 RotateDSKeys(u32 keys, int rotation)
{
    static const int kSource[4][12] = {
        {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11},
        {1, 11, 2, 3, 7, 6, 4, 5, 8, 9, 0, 10},
        {11, 10, 2, 3, 5, 4, 7, 6, 8, 9, 1, 0},
        {10, 0, 2, 3, 6, 7, 5, 4, 8, 9, 11, 1},
    };
    if (rotation <= 0 || rotation > 3)
        return keys;
    u32 out = keys & ~0xFFFu;
    for (int i = 0; i < 12; i++)
        out |= ((keys >> kSource[rotation][i]) & 1u) << i;
    return out;
}

// Every applet notification goes to the log with the time it came (HOME
// menu, operation mode, exit request). With the default focus handling
// mode the system suspends the process at once on HOME, before any of
// them can be handled (Log 18).
void LogAppletHook(AppletHookType hook, void* rumble)
{
    switch (hook)
    {
    case AppletHookType_OnFocusState:
        LogPrint("applet: focus state %d\n", (int)appletGetFocusState());
        // The Rumble Pak's vibration stops with the game (the next frame
        // starts it again).
        if (rumble && appletGetFocusState() != AppletFocusState_InFocus)
            static_cast<Rumble*>(rumble)->Stop();
        break;
    case AppletHookType_OnOperationMode:
        LogPrint("applet: operation mode %d\n", (int)appletGetOperationMode());
        break;
    case AppletHookType_OnPerformanceMode:
        LogPrint("applet: performance mode %d\n", (int)appletGetPerformanceMode());
        break;
    case AppletHookType_OnExitRequest:
        LogPrint("applet: exit request\n");
        break;
    case AppletHookType_OnResume:
        LogPrint("applet: resume\n");
        break;
    default:
        LogPrint("applet: hook %d\n", (int)hook);
        break;
    }
}

bool NxlinkActive = false;

// With nxlink, stdout and stderr go to the host. Otherwise stray printf
// output (rare messages of the core) goes to stdout.log and Mesa's messages
// to stderr.log; the frontend log itself is melonDS.log (see Log.h).
//
// stdout is fully buffered: the core prints on the emulation thread, and
// some of its prints can be long (DSi_NWifi dumps up to 64 KB of an unknown
// HTC command, 16 bytes a line). Line buffering wrote each line to the card
// at about 2.8 ms, which once held the thread for 30 s, past the 15 s the
// system gives for closing from HOME. The buffer is written when full and
// at exit (CloseStdio); a crash can lose its last part. stderr (Mesa, rare)
// stays line-buffered so that a crash keeps it.
constexpr size_t kStdoutBuffer = 64 * 1024;

void OpenStdio()
{
    MakeDirs(kDataDir);

    if (__nxlink_host.s_addr != 0 && R_SUCCEEDED(Network::AcquireSockets("nxlink")))
    {
        nxlinkStdio();
        NxlinkActive = true;
        return;
    }

    // Those of the run before are kept (stderr.prev.log: Mesa's last words
    // before a crash), as melonDS.log is (Log.h).
    KeepPreviousFile("stdout.log", "stdout.prev.log");
    KeepPreviousFile("stderr.log", "stderr.prev.log");
    if (freopen(DataPath("stdout.log").c_str(), "w", stdout))
        setvbuf(stdout, nullptr, _IOFBF, kStdoutBuffer);
    if (freopen(DataPath("stderr.log").c_str(), "w", stderr))
        setvbuf(stderr, nullptr, _IOLBF, 0);
}

void CloseStdio()
{
    fflush(stdout);
    fflush(stderr);
    if (NxlinkActive)
        Network::ReleaseSockets("nxlink");
}

void LogSystemInfo()
{
    LogPrint("melonDS NX2 %s (melonDS master %s, version %s), built %s %s\n", MELONDS_NX2_VERSION, MELONDS_NX2_UPSTREAM,
             MELONDS_VERSION, __DATE__, __TIME__);

    const u32 hos = hosversionGet();
    LogPrint("system: version %u.%u.%u, applet type %d\n",
             HOSVER_MAJOR(hos), HOSVER_MINOR(hos), HOSVER_MICRO(hos), (int)appletGetAppletType());

    s32 priority = 0;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    LogPrint("cores: process mask 0x%llx, main thread on core %d, priority 0x%x\n",
             (unsigned long long)ProcessCoreMask(), MainThreadCore(), priority);

    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    LogPrint("memory: %llu MiB available, %llu MiB used\n",
             (unsigned long long)(total >> 20), (unsigned long long)(used >> 20));
}

std::string StartDirectory()
{
    if (FILE* f = fopen(DataPath("lastdir.txt").c_str(), "r"))
    {
        char line[1024] = {};
        bool ok = fgets(line, sizeof(line), f) != nullptr;
        fclose(f);
        line[strcspn(line, "\r\n")] = '\0';
        // A path on the card (an empty one passed DirExists): a folder, or
        // a zip whose ROMs the list showed.
        if (ok && strstr(line, ":/") && (DirExists(line) || (Archive::IsZipName(line) && FileExists(line))))
            return line;
    }

    if (DirExists(kDefaultRomDir))
        return kDefaultRomDir;
    return "sdmc:/";
}

void SaveLastDirectory(const std::string& dir)
{
    if (FILE* f = fopen(DataPath("lastdir.txt").c_str(), "w"))
    {
        fprintf(f, "%s\n", dir.c_str());
        fclose(f);
    }
}

// Shown with the text console when OpenGL cannot start.
void ShowFatalError(const char* message)
{
    consoleInit(nullptr);
    const std::string text = std::string("melonDS NX2 " MELONDS_NX2_VERSION " (melonDS " MELONDS_VERSION ")\n\n") +
                             message + "\n\nLog: " + DataPath("melonDS.log") + "\n\nPress + to exit.\n";
    // Not printf: OpenStdio() sent stdout to stdout.log. This is the device
    // consoleInit() has just put on the screen.
    if (const devoptab_t* screen = devoptab_list[STD_OUT]; screen && screen->write_r)
        screen->write_r(__getreent(), nullptr, text.c_str(), text.size());

    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop())
    {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
            break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
}

// Logs each step of the shutdown before it runs, with the time the step
// before took.
class ExitTrace
{
public:
    void Step(const char* name)
    {
        const u64 now = TimeUS();
        if (Current)
            LogPrint("exit: %s (%s took %.1f ms)\n", name, Current, (now - StepStart) / 1000.0);
        else
        {
            LogPrint("exit: %s\n", name);
            Start = now;
        }
        Current = name;
        StepStart = now;
    }

    void Done()
    {
        const u64 now = TimeUS();
        LogPrint("exit: all steps done (%s took %.1f ms; %.1f ms in all, log writes included)\n",
                 Current ? Current : "-", (now - StepStart) / 1000.0, (now - Start) / 1000.0);
    }

private:
    const char* Current = nullptr;
    u64 Start = 0;
    u64 StepStart = 0;
};

}

int main(int argc, char* argv[])
{
    UtilInit();
    RegisterThread("main", threadGetCurHandle(), MainThreadCore());
    OpenStdio();
    LogInit(NxlinkActive);
    LogSystemInfo();
    LogReportPrevious();

    // Before the video: the output resolution is chosen at startup.
    Config config;
    config.Load();
    if (config.FromOldFile())
        config.Save(); // in today's form at once; the window below tells about it
    EnsureWifiMac(config);
    const bool output720 = config.Get(SettingId::OutputResolution) == kOutput720p;

    Video video;
    if (!video.Init(output720 ? 1280 : 1920, output720 ? 720 : 1080))
    {
        LogPrint("exiting: OpenGL did not start\n"); // not a crash, for the next run's report
        LogShutdown();
        ShowFatalError("Could not start OpenGL (EGL + Zink).");
        CloseStdio();
        return 1;
    }

    Theme::Load();
    UiRender ui;
    UiFont font;
    if (!ui.Init() || !font.Init())
    {
        video.Shutdown();
        LogPrint("exiting: the interface did not start\n");
        LogShutdown();
        ShowFatalError("Could not start the interface (OpenGL shaders or fonts).");
        CloseStdio();
        return 1;
    }
    const std::string systemFonts = font.SharedFontSummary();

    Input input;
    input.Init();

    Audio audio;
    audio.Init(); // the emulator runs without sound if this fails

    Emulator emu;
    RomInfoCache roms;
    roms.Start();
    ReleaseFeed releases;
    Updater updater(argc > 0 && argv[0] ? argv[0] : "");
    Achievements achievements;
    emu.SetProgressCalls([&] { return achievements.SaveProgress(); },
                         [&](const u8* data, u32 size) { achievements.OnStateLoaded(data, size); });
    // Holds GL textures: goes before the GL context (see the end of main).
    auto library = std::make_unique<Library>(roms, font, config, releases, updater, StartDirectory());
    PlayTimes playTimes(DataPath("playtime.txt"));
    playTimes.Load();
    library->SetPlayTimes(playTimes);
    library->SetJITAvailable(Emulator::JITAvailable());
    library->SetSystemFonts(systemFonts);
    Emulator::RecoverFirmwareFiles();
    library->SetBios(Emulator::CheckBios());
    SettingsScreen settings(font, config);
    bool inSettings = false;
    // The in-game menu (holds GL textures too: closed before the GL context).
    GameMenu menu(font, config);
    const auto pictureAt = [&](const std::string& url) { return achievements.PictureAt(url); };
    menu.SetPictures(pictureAt);
    library->SetPictures(pictureAt);
    bool inMenu = false;
    // The GBA slot's ROM list, over the menu; the controller's vibration
    // for the Rumble Pak (Settings > Input > Rumble Pak vibration).
    GbaPicker gbaPicker(font);
    bool inGbaPicker = false;
    std::string gbaError; // why the GBA slot's cartridge is not in, for the menu
    Rumble rumble;
    float rumbleAmplitude = 0.f;

    Clocks clock;
    clock.Init(); // the CPU and GPU stay at the system's rates if this fails

    // The charger (the GPU clock's maximum needs one, see applySettings),
    // the battery and the CPU's real speed, logged once a second in game.
    PowerMonitor power;
    power.Init();

    PerfMonitor perf;
    perf.SetClock(clock.Cpu.Check(), clock.Cpu.IsMax());
    perf.SetGpuClock(clock.Gpu.Check(), clock.Gpu.IsMax());
    Canvas overlay(1, 1);
    bool showOverlay = false, overlayDetails = false;
    bool overlayChanged = true;
    Video::OverlayRoom overlayRoom;
    auto drawOverlay = [&]()
    {
        overlayRoom = video.GetOverlayRoom();
        perf.DrawOverlay(overlay, overlayDetails, overlayRoom.Width, overlayRoom.Height);
        overlayChanged = true;
    };

    Pacing pacing = Pacing::Vsync; // Video::Init set swap interval 1
    perf.SetPacing(PacingName(pacing));
    perf.SetPresent(FrameQueueName(video.GetFrameQueue()), video.SwapInterval());

    // The frame delay applies where the GPU wait of the one frame queue
    // paces the loop (see FrameDelay).
    FrameDelay frameDelay;
    auto delayApplies = [&]()
    {
        return pacing == Pacing::Vsync && video.GetFrameQueue() == FrameQueue::OneFrame;
    };
    auto updateDelay = [&]()
    {
        video.SetFrameDelay(frameDelay.GetMode() == DelayMode::Auto && delayApplies());
        perf.SetDelay(DelayModeName(frameDelay.GetMode()));
    };
    updateDelay();

    // Ends the current report window (perf, audio, JIT), so that each covers
    // one setting only.
    auto report = [&]()
    {
        perf.Report(audio.TakeStats());
        perf.LogJIT(Emulator::TakeJITStats());
        perf.LogRenderer(emu.TakeRendererStats());
        perf.LogPresent(video.TakePresentStats());
        perf.LogLatency(video.TakeLatencyStats(), video.LatencyKey());
        perf.LogDelay(frameDelay.TakeStats());
    };

    bool inGame = false;
    std::string currentGame; // its Config::GameKey; empty for the firmware
    Tilt tilt;               // for Auto-rotate
    int autoTurn = 0;        // its turn that counts (Tilt::Turn, held while the player tilts for the motion pak)
    Motion motion;           // for the Motion Pack or Motion Pak in the GBA slot
    bool rotateButtons = false; // Turn buttons too: the D-pad and buttons turn as far as the DS's pictures
    int menuTurn = 0;        // the same for the D-pad in the menus, as the menus themselves (View::Turn)
    Controls controls;
    TouchPointer touchPointer;
    bool stickPointer = false; // Right stick pointer
    bool fastForward = false;     // this frame
    bool fastWasRefused = false;  // the frame before: the game's wireless was on in a fast room
    int fastForwardFrames = 0;    // frames per shown frame; 0: as many as fit (Max)
    // What a stretch of fast-forward achieved, logged when it ends.
    u64 ffStartUS = 0, ffEmulated = 0, ffShown = 0;
    // Its speed now (1: the normal 60 frames per second; 0: not measured
    // yet), from where the step before the last one began.
    double ffSpeed = 0;
    u64 ffStepUS = 0, ffStepFrames = 0, ffPrevStepUS = 0, ffPrevStepFrames = 0;
    float ffWidth = 0; // of its message: it only grows, so that the box keeps still
    auto startFastForward = [&]()
    {
        ffStartUS = ffStepUS = ffPrevStepUS = TimeUS();
        ffEmulated = ffShown = ffStepFrames = ffPrevStepFrames = 0;
        ffSpeed = 0;
        ffWidth = 0;
        LogPrint("message: Fast-forward\n");
    };
    auto measureFastForward = [&]()
    {
        const u64 now = TimeUS();
        if (now - ffStepUS < kSpeedStepUS)
            return;
        ffSpeed = (ffEmulated - ffPrevStepFrames) * 1e6 / (now - ffPrevStepUS) / kTargetFrameRate;
        ffPrevStepUS = ffStepUS;
        ffPrevStepFrames = ffStepFrames;
        ffStepUS = now;
        ffStepFrames = ffEmulated;
    };
    auto endFastForward = [&]()
    {
        const double seconds = (TimeUS() - ffStartUS) / 1e6;
        if (ffShown && seconds > 0)
            LogPrint("fast-forward: %llu frames in %.2f s = %.2fx speed, %llu shown (%.0f fps)\n",
                     (unsigned long long)ffEmulated, seconds, ffEmulated / seconds / kTargetFrameRate,
                     (unsigned long long)ffShown, ffShown / seconds);
    };

    // A message in the top-right corner during a game ("Quick save"). While
    // fast-forward is on and there is no other message, its speed.
    std::string toastText;
    u64 toastUntilMS = 0;
    ProgressTags progressTags; // in the lower right corner
    bool showProgress = true;
    UnlockCard unlockCard; // instead of the text, while it shows an achievement
    auto showToast = [&](const std::string& text, u64 ms = kToastMS)
    {
        unlockCard.Clear();
        toastText = text;
        toastUntilMS = TimeMS() + ms;
        LogPrint("message: %s\n", text.c_str());
    };
    auto drawToast = [&](UiRender& r)
    {
        const u64 now = TimeMS();
        const bool message = now < toastUntilMS && !toastText.empty();
        if (!message && !fastForward)
            return;
        const u64 left = message ? toastUntilMS - now : kToastMS;
        if (message && unlockCard.Shown())
        {
            unlockCard.Draw(r, font, std::min(1.f, (float)left / kToastFadeMS));
            return;
        }
        const float alpha = left < kToastFadeMS && !fastForward ? (float)left / kToastFadeMS : 1.f;
        auto fade = [&](u32 color) { return ((u32)(((color >> 24) & 0xFF) * alpha) << 24) | (color & 0xFFFFFF); };
        font.SetScale(r.Scale());
        const Palette& c = Theme::Colors();
        std::string text = toastText;
        float w = 0;
        if (!message)
        {
            char speed[16];
            snprintf(speed, sizeof(speed), " %.1f\xC3\x97", ffSpeed);
            text = std::string(T("Fast-forward")) + speed;
            ffWidth = w = std::max(ffWidth, font.Measure(text.c_str(), 20, FontWeight::Medium) + 48);
            if (ffSpeed == 0)
                text = T("Fast-forward"); // the number's place is kept
        }
        else
            // An achievement's title can be longer than the screen is wide.
            w = std::min(r.Width() - 48, font.Measure(text.c_str(), 20, FontWeight::Medium) + 48);
        const float x = r.Width() - 24 - w, y = 24;
        r.Rect(x, y, w, 52, fade(c.Panel & 0xF0FFFFFF), 26);
        font.Draw(r, x + 24, y + 13, text.c_str(), 20, fade(c.Ink), FontWeight::Medium, message ? w - 47 : 0);
    };
    auto drawOverGame = [&](UiRender& r)
    {
        if (stickPointer)
            touchPointer.Draw(r, video.BottomScreen());
        progressTags.Update(showProgress ? achievements.GetIndicators() : Achievements::Indicators(), TimeMS());
        progressTags.Draw(r, font);
        drawToast(r);
    };
    u64 lastFrameEnd = 0;
    u64 lastSwapUS = 0; // the previous frame's eglSwapBuffers
    bool gpuMaxHeldBack = false; // GPU clock Maximum chosen, but on battery (see applySettings)

    // Puts the settings that take effect at once into place: those of the
    // running game (its own over those of all games), or of all games
    // outside a game. The CPU clock only changes during a game.
    auto applySettings = [&]()
    {
        const SettingValues v = config.Effective(inGame ? currentGame : "");
        auto get = [&](SettingId id) { return v[(size_t)id]; };
        bool changed = false;

        const Pacing newPacing = (Pacing)std::clamp(get(SettingId::Pacing), 0, (int)Pacing::Count - 1);
        const FrameQueue newQueue = (FrameQueue)std::clamp(get(SettingId::FrameQueue), 0, (int)FrameQueue::Count - 1);
        const DelayMode newDelay = get(SettingId::FrameDelay) == kDelayAuto ? DelayMode::Auto : DelayMode::Off;
        const bool newClockMax = inGame && get(SettingId::CpuClock) == kClockMax && clock.Cpu.Available();
        // The GPU at its maximum only with a charger: on battery the system
        // then runs the CPU and the GPU at half speed (SWITCH2.md Logs 38-42).
        // The main loop calls this again when the charger comes or goes.
        const bool wantGpuMax = inGame && get(SettingId::GpuClock) == kClockMax && clock.Gpu.Available();
        const bool newGpuMax = wantGpuMax && !power.OnBattery();
        // Each report covers one setting only: end it before a change.
        if (inGame && !inMenu && (newPacing != pacing || newQueue != video.GetFrameQueue() ||
                       newDelay != frameDelay.GetMode() || newClockMax != clock.Cpu.IsMax() ||
                       newGpuMax != clock.Gpu.IsMax()))
            report();

        if (newPacing != pacing)
        {
            pacing = newPacing;
            audio.ResetRate(); // the other pacings run at the base rate
            perf.SetPacing(PacingName(pacing));
            changed = true;
        }
        if (newQueue != video.GetFrameQueue())
        {
            video.SetFrameQueue(newQueue);
            perf.SetPresent(FrameQueueName(newQueue), video.SwapInterval());
            changed = true;
        }
        if (newDelay != frameDelay.GetMode())
        {
            frameDelay.SetMode(newDelay);
            changed = true;
        }
        if (changed)
            updateDelay();
        if (get(SettingId::AudioLatency) != audio.TargetIndex())
            audio.SetTarget(get(SettingId::AudioLatency));
        if (newClockMax != clock.Cpu.IsMax())
        {
            clock.Cpu.SetMax(newClockMax);
            perf.SetClock(clock.Cpu.Check(), clock.Cpu.IsMax());
        }
        if (newGpuMax != clock.Gpu.IsMax())
        {
            clock.Gpu.SetMax(newGpuMax);
            perf.SetGpuClock(clock.Gpu.Check(), clock.Gpu.IsMax());
        }
        const bool gpuHeldBack = wantGpuMax && !newGpuMax;
        if (gpuHeldBack != gpuMaxHeldBack)
        {
            if (gpuHeldBack)
            {
                LogPrint("clock: on battery: the GPU stays at the system clock (at its maximum the CPU and GPU would run at half speed)\n");
                showToast(T("On battery: GPU clock at the system rate"));
            }
            else if (wantGpuMax)
            {
                LogPrint("clock: charger connected: the GPU clock at its maximum again\n");
                showToast(T("Charger connected: GPU clock at maximum"));
            }
            gpuMaxHeldBack = gpuHeldBack;
        }
        showOverlay = get(SettingId::Overlay) != 0;
        overlayDetails = get(SettingId::OverlayDetails) != 0;
        // The language: System follows the console's. Japanese, Chinese and
        // Korean need the console's fonts for them (UiFont).
        static const Language kLanguageOf[] = {
            Language::English, // System: replaced below
            Language::English, Language::Japanese, Language::French,  Language::German,
            Language::Italian, Language::Spanish,  Language::Chinese, Language::Korean,
        };
        const int choice = std::clamp(get(SettingId::Language), 0, (int)kLanguageKorean);
        Language language = choice == kLanguageSystem ? SystemLanguage() : kLanguageOf[choice];
        // A character each needs that only its font has.
        const char* probe = language == Language::Japanese ? "\u3042"   // HIRAGANA A
                            : language == Language::Chinese ? "\u4EEC" // CJK "men", simplified only
                            : language == Language::Korean  ? "\uD55C" // HANGUL SYLLABLE HAN
                                                            : nullptr;
        if (probe && !font.CanRender(probe))
        {
            LogPrint("lang: no font for %s; English instead\n", LanguageName(language));
            language = Language::English;
        }
        if (language != UiLanguage())
        {
            SetUiLanguage(language);
            font.SetLanguage(language);
            LogPrint("lang: %s\n", LanguageName(language));
        }
        // Auto-rotate starts from the way the picture is turned now: lying
        // flat, the sensors do not tell.
        const bool autoRotate = get(SettingId::AutoRotate) != 0;
        if (autoRotate && !tilt.Active())
            autoTurn = video.GetDisplay().Turn;
        tilt.SetActive(autoRotate, autoTurn);
        motion.SetActive(emu.MotionPakInserted(), tilt.Active());
        video.SetDisplay(DisplayFrom(v, autoTurn));
        rotateButtons = get(SettingId::RotateButtons) != 0;
        stickPointer = get(SettingId::StickPointer) != 0;
        touchPointer.SetLook(get(SettingId::PointerSpeed), get(SettingId::PointerStyle), get(SettingId::PointerSize));
        controls.SetBindings(WithPointer(config.EffectiveBinds(inGame ? currentGame : ""), stickPointer),
                             get(SettingId::FastForwardMode) == kFastForwardToggle);
        static const int kFastForwardFrames[] = {2, 3, 4, 0};
        fastForwardFrames = kFastForwardFrames[std::clamp(get(SettingId::FastForwardSpeed), 0, 3)];
        emu.SetCheatsEnabled(inGame && get(SettingId::Cheats) != 0);
        emu.SetMicMode((Emulator::MicMode)std::clamp(get(SettingId::MicInput), 0, 2));
        static const float kRumbleAmplitude[] = {0.f, 0.45f, 0.9f};
        rumbleAmplitude = kRumbleAmplitude[std::clamp(get(SettingId::Rumble), 0, 2)];
        controls.SetGuitarGrip(emu.GuitarGripInserted());
        UiSound::SetLevel(get(SettingId::MenuSounds));
        // Not while the USB link plays (nosave): what made-up input unlocks
        // would go to the player's account.
        achievements.SetEnabled(!emu.SavesOff() && get(SettingId::Achievements) != 0);
        showProgress = get(SettingId::AchievementProgress) != 0;
        // One game's settings may be open: the level there is not v's.
        const bool ofGame = inSettings && !settings.Game().empty();
        if (UiSound::SetUnlockLevel(ofGame ? config.Get(SettingId::UnlockSound, settings.Game())
                                           : get(SettingId::UnlockSound)) &&
            inSettings && !settings.AtCategories())
            UiSound::Unlock(); // to hear what was chosen
        drawOverlay();
    };
    applySettings();

    auto beginSession = [&](const std::string& name)
    {
        inGame = true;
        toastUntilMS = 0; // before applySettings, whose messages are for this game
        applySettings();
        // The button that started the game does nothing in it: a game that
        // goes on where it was closed reads the buttons from its first frame.
        controls.Reset();
        controls.Suppress(input.Held());
        touchPointer.Reset();
        fastForward = false;
        audio.Attach(emu.GetNDS());
        audio.ResetRate();
        audio.TakeStats(); // count from the first frame
        Emulator::TakeJITStats();
        video.TakePresentStats();
        video.SetLatencyActive(true);
        frameDelay.Reset();
        emu.TakeRender2DTicks();
        emu.TakeRendererStats();
        perf.SetJIT(emu.JITEnabled());
        perf.SetRenderer(emu.RendererLabel(), emu.Renderer() != RendererKind::Software);
        perf.BeginSession(name);
        drawOverlay();
        lastFrameEnd = TimeUS();
        lastSwapUS = 0;
        gbaError = emu.TakeGbaNote();
        if (!gbaError.empty())
            showToast(TF("GBA slot: %s", gbaError.c_str()));
        if (!emu.RendererNote().empty())
            showToast(emu.RendererNote());
        achievements.StartGame(emu.GetNDS(), emu.RomHashes());
    };

    // The GBA slot as the menu shows it.
    auto gbaView = [&]()
    {
        GameMenu::GbaView view;
        view.Available = emu.HasGbaSlot();
        const GbaSlotOptions& in = emu.InsertedGba();
        if (in.Kind == kGbaGame)
            view.Inserted = emu.GbaTitle();
        else if (in.Kind != kGbaNone)
            view.Inserted = Setting(SettingId::GbaSlot).Label(in.Kind);
        view.Error = gbaError;
        view.Solar = emu.SolarLevel();
        return view;
    };
    // Puts the cartridge the settings now name into the slot (from the menu).
    auto applyGba = [&]()
    {
        const GbaSlotOptions want = GbaFor(config, currentGame);
        gbaError.clear();
        if (!(want == emu.InsertedGba()) && !emu.InsertGba(want, gbaError))
            LogPrint("gba: %s\n", gbaError.c_str());
        controls.SetGuitarGrip(emu.GuitarGripInserted());
        motion.SetActive(emu.MotionPakInserted(), tilt.Active());
        menu.SetGba(gbaView());
    };
    // The list of GBA ROMs, from the chosen ROM's folder (or zip), the
    // folder of the last choice, or fallbackDir. Its choice goes to the
    // settings screen when that is open, otherwise to the game's GBA slot.
    auto openGbaPicker = [&](const std::string& rom, const std::string& fallbackDir)
    {
        std::string zip, inner;
        std::string dir = rom.empty() ? config.Extra("gba.lastdir")
                                      : (Archive::Split(rom, zip, inner) ? zip : FolderOfROM(rom));
        if (dir.empty())
            dir = fallbackDir;
        gbaPicker.Open(dir.empty() ? std::string("sdmc:/") : dir, rom);
        inGbaPicker = true;
    };

    // A box over the library for a frame while a game starts, with a bar
    // when progress (0 to 1) is given.
    auto presentStartBox = [&](const std::string& text, float progress)
    {
        library->SetTurn(video.GetDisplay().Turn); // before the main loop too
        video.PresentUi(ui, [&](UiRender& r)
        {
            library->Render(r);
            font.SetScale(r.Scale());
            const Palette& c = Theme::Colors();
            r.Rect(0, 0, r.Width(), r.Height(), 0x80000000);
            const float w = 460, h = 90, x = (r.Width() - w) / 2, y = (r.Height() - h) / 2 - 20;
            r.Rect(x, y, w, h, c.Panel, 20);
            const float tw = font.Measure(text.c_str(), 20, FontWeight::Medium);
            const bool bar = progress >= 0;
            font.Draw(r, x + (w - tw) / 2, y + (bar ? 20 : 30), text.c_str(), 20, c.Ink, FontWeight::Medium);
            if (bar)
            {
                const float bx = x + 40, bw = w - 80, by = y + 60;
                r.Rect(bx, by, bw, 8, c.Line, 4);
                r.Rect(bx, by, std::max(8.f, bw * std::min(progress, 1.f)), 8, c.Accent, 4);
            }
        });
    };

    // Before a game starts with the OpenGL renderer, whose setup (shaders,
    // textures) takes a moment.
    auto noteRendererStart = [&](const BootOptions& options)
    {
        if (options.Renderer != RendererKind::Software)
            presentStartBox(T("Starting the renderer"), -1);
    };

    WirelessPace wirelessPace(FrameDelay::kRefreshUS);

    // Where the game to start was closed the last time.
    Resume::Place place;
    u64 gameFrames = 0;   // since it started
    bool wirelessRefused = false; // told that a fast room does not know its wireless
    bool resumed = false; // it went on from there, or from a save state slot

    // resume: goes on at that place.
    auto startGame = [&](const std::string& path, bool resume)
    {
        config.Save();
        const std::string key = Config::GameKeyForROM(path);
        std::string err;
        BootOptions options = WithUser(WithWifi(BootFrom(config.Effective(key)), config), config, key);
        options.Gba = GbaFor(config, key);
        options.FastRoom = Network::InFastSession();
        wirelessRefused = false;
        // A ROM in a zip is unzipped first: a box with its progress, at most
        // every 150 ms, then the renderer's.
        Emulator::LoadProgress progress;
        u64 lastBoxUS = 0;
        if (Archive::IsMember(path))
            progress = [&](u64 done, u64 total)
            {
                const u64 now = TimeUS();
                if (done < total && lastBoxUS && now - lastBoxUS < 150000)
                    return;
                lastBoxUS = now;
                if (done >= total && options.Renderer != RendererKind::Software)
                    noteRendererStart(options);
                else
                    presentStartBox(TF("Unzipping\xE2\x80\xA6 %d%%", total ? (int)(done * 100 / total) : 0),
                                    total ? (float)done / total : 0.f);
            };
        else
            noteRendererStart(options);
        // Unzipping is all CPU work (inflating, the CRC): the CPU at its
        // maximum meanwhile, then back to the rate before; applySettings
        // then sets the game's. The CPU's maximum brings no slowdown on
        // battery (SWITCH2.md Log 41).
        const bool boost = Archive::IsMember(path) && clock.Cpu.Available() && !clock.Cpu.IsMax() &&
                           clock.Cpu.SetMax(true);
        const bool loaded = emu.LoadROM(path, audio.SampleRate(), options, err, progress);
        if (boost)
            clock.Cpu.SetMax(false);
        if (!loaded)
        {
            LogPrint("error: %s\n", err.c_str());
            library->SetMessage(err);
            return;
        }
        if (config.HasGame(key))
            LogPrint("settings: %s has settings of its own\n", key.c_str());
        // After the link's "nosave" a game leaves nothing behind: it is not
        // in the recent games either, and its time is not counted.
        if (!emu.SavesOff())
        {
            library->NoteLaunched(path);
            playTimes.Start(key);
        }
        currentGame = key;
        beginSession(path);

        gameFrames = 0;
        resumed = false;
        if (options.DSi && !emu.IsDSi())
            showToast(T("Fast room: the game runs as on a DS"));
        if (!resume)
            return;
        // Before the first frame. What does not load leaves the game at its
        // beginning.
        if (place.Checksum != emu.CartChecksum())
            err = T("The ROM is another one now");
        else
            resumed = emu.LoadPlace(Resume::PathFor(path), err);
        if (!resumed)
        {
            LogPrint("resume: %s\n", err.c_str());
            showToast(TF("Started over: %s", err.c_str()), kPlaceToastMS);
        }
        else if (config.Get(SettingId::Resume, key) == kResumeAlways) // else the player chose it just now
        {
            const std::string when = FormatWhen(place.ClosedAt);
            showToast(when.empty() ? std::string(T("Resumed")) : TF("Resumed from %s", when.c_str()), kPlaceToastMS);
        }
        audio.ResetRate();
        audio.TakeStats();
        lastFrameEnd = TimeUS();
    };
    // Starts a game from the list, or first asks whether to go on where it
    // was closed.
    auto launchGame = [&](const std::string& path)
    {
        const int choice = config.Get(SettingId::Resume, Config::GameKeyForROM(path));
        place = choice == kResumeOff ? Resume::Place() : Resume::Look(path);
        if (place.Is == Resume::Place::Kind::Ready && choice == kResumeAsk)
        {
            library->AskResume(path, place);
            return;
        }
        startGame(path, place.Is == Resume::Place::Kind::Ready);
        if (inGame && place.Is == Resume::Place::Kind::SaveChanged)
            showToast(T("Started over: the save file has changed"), kPlaceToastMS);
    };

    auto startFirmware = [&]()
    {
        config.Save();
        std::string err;
        BootOptions options = WithUser(WithWifi(BootFrom(config.Effective("")), config), config, "");
        options.Gba = GbaFor(config, "");
        noteRendererStart(options);
        if (!emu.BootFirmware(audio.SampleRate(), options, err))
        {
            LogPrint("error: %s\n", err.c_str());
            library->SetMessage(err);
            return;
        }
        currentGame.clear();
        beginSession(emu.IsDSi() ? "DSi firmware" : "DS firmware");
    };

    // closed: by the player, who can go on there the next time (Resume.h); not
    // when the game itself ended.
    auto stopGame = [&](bool closed)
    {
        if (!inGame)
            return;
        // While everything is still there; written when the save is on the
        // card, which counts more.
        const std::string rom = emu.ROMPath();
        const bool keeps = closed && !emu.SavesOff() && !rom.empty() && config.Get(SettingId::Resume, currentGame) != kResumeOff;
        std::unique_ptr<melonDS::Savestate> state;
        const bool inWireless = emu.WirelessOn();
        place = Resume::Place();
        if (keeps)
        {
            const u64 start = TimeUS();
            place.ClosedAt = UTCNow();
            place.Checksum = emu.CartChecksum();
            if (emu.InsertedGba().Kind == kGbaGame)
                place.GbaRom = emu.InsertedGba().RomPath;
            place.Picture.resize(SaveStates::kThumbWidth * SaveStates::kThumbHeight * 4);
            if (!emu.TopScreenRGBA(place.Picture.data()) && !video.ReadTopScreen(*emu.GetNDS(), place.Picture.data()))
                place.Picture.clear();
            state = emu.MakeState();
            LogPrint("resume: state %s in %.1f ms\n", state ? "made" : "could not be made", (TimeUS() - start) / 1000.0);
        }
        if (inMenu)
        {
            inMenu = false;
            inSettings = false;
            inGbaPicker = false;
            menu.Close();
            LogPrint("menu: closed with the game\n");
        }
        rumble.Stop();
        if (fastForward)
            endFastForward();
        LatencySummary latency[LatencyStats::kKeys];
        video.TakeLatencySession(latency);
        video.SetLatencyActive(false);
        perf.LogLatencySession(latency);
        perf.EndSession();
        audio.Attach(nullptr);
        achievements.StopGame(); // before the memory it reads goes
        unlockCard.Clear();
        progressTags.Clear();
        emu.Unload();
        std::string placeError;
        if (state && !resumed && gameFrames < kPlaceFrames && Resume::Look(rom).Is == Resume::Place::Kind::Ready)
            LogPrint("resume: only %llu frames since the start; the earlier place stays\n", (unsigned long long)gameFrames);
        else if (state)
            Resume::Keep(rom, *state, place, placeError);
        else if (!rom.empty() && !emu.SavesOff())
            Resume::Forget(rom);
        if (keeps && !state)
            placeError = T(inWireless ? "Not during wireless play" : "The state could not be made");
        playTimes.Stop();
        if (!rom.empty())
            playTimes.Save();
        state.reset();
        place = Resume::Place();
        library->RefreshSave(); // the save is on the card now
        // Started by the game's first frame through melonAP (Platform
        // Net_SendPacket): the sockets would stay up for nothing.
        Network::StopInternet();
        inGame = false;
        currentGame.clear();
        gbaError.clear();
        applySettings(); // back to those of all games, the clock to the system's
        if (!placeError.empty())
            library->SetMessage(TF("Your place could not be kept: %s", placeError.c_str()));
        if (const std::vector<std::string> lost = emu.TakeLostSaves(); !lost.empty())
        {
            std::string text = T("What the game saved last could not be written to the SD card and is lost. Check the card's free space and condition.");
            for (const std::string& name : lost)
                text += "\n" + name;
            library->ShowNotice(T("The save could not be written"), text);
        }
    };

    // The in-game menu: the game waits (no frames, no sound, no latency
    // records; the statistics leave the time out) until it closes.
    u64 menuOpenedUS = 0;
    bool menuLive = false; // the game goes on behind it (openMenu)
    int menuFrames = 0; // since it opened
    auto openMenu = [&]()
    {
        if (fastForward)
        {
            endFastForward();
            fastForward = false;
        }
        report();
        perf.Pause();
        video.SetLatencyActive(false, true);
        // In a fast room the others play on. A game that stood still would
        // hold theirs up, and after a moment the wireless would end.
        menuLive = Network::InFastSession() && emu.WirelessOn();
        if (menuLive)
            emu.SetGuitarKeys(0);
        else
            audio.Attach(nullptr);
        emu.SetMicBlow(false);
        rumble.Stop();
        playTimes.Pause();

        GameMenu::GameInfo info;
        info.Live = menuLive;
        info.GameKey = currentGame;
        RomInfo rom;
        const std::string path = emu.ROMPath();
        info.HasROM = !path.empty();
        const char* console = emu.IsDSi() ? "DSi" : "DS";
        if (info.HasROM)
        {
            info.Title = library->GameTitle(path, &rom);
            info.Icon = rom.HasIcon ? rom.Icon : nullptr;
            info.Animation = rom.Animation;
            // From a minute on the play time in the place of "Paused", which
            // the footer says too: there is no room for both.
            info.Detail = (rom.GameCode[0] ? std::string(rom.GameCode) + " \xC2\xB7 " : "") + console;
            if (const u64 played = playTimes.Of(currentGame).Seconds; played >= 60)
                info.Detail += " \xC2\xB7 " + FormatPlayTime(played);
            else if (!menuLive)
                info.Detail = std::string(T("Paused")) + " \xC2\xB7 " + info.Detail;
            info.StateName = FileNameOf(SaveStates::StatePath(path, 1));
            info.Cheats = emu.Cheats();
            info.CheatName = FileNameOf(emu.CheatPath());
        }
        else
        {
            info.Title = TF("%s firmware", console);
            info.Detail = menuLive ? "" : T("Paused");
        }
        menu.Open(info);
        menu.SetGba(gbaView());
        menu.SetLid(emu.LidClosed());
        menu.SetUndo(emu.CanUndoLoad());
        const u64 t0 = TimeUS();
        if (info.HasROM)
            for (int i = 1; i <= SaveStates::kSlots; i++)
                menu.SetSlot(i, SaveStates::ReadSlot(path, i));
        const u64 t1 = TimeUS();
        menu.SetAchievements(achievements.GetList());
        LogPrint("menu: opened (slots read in %.1f ms, achievements in %.1f ms)\n", (t1 - t0) / 1000.0,
                 (TimeUS() - t1) / 1000.0);
        // Otherwise only when the game ends, which a crash or an empty
        // battery would cut off.
        if (playTimes.Unsaved() >= kPlayTimeSaveS)
        {
            const u64 start = TimeUS();
            playTimes.Save();
            LogPrint("play time: written in %.1f ms\n", (TimeUS() - start) / 1000.0);
        }
        menuOpenedUS = TimeUS();
        menuFrames = 0;
        inMenu = true;
    };
    // What the update from 2.0 or before changed, with the games' titles as
    // the library shows them.
    auto openNotice = [&](UpdateNotice& notice)
    {
        const std::vector<Config::MovedRotation>& moved = config.MovedRotations();
        std::vector<RomInfo> infos(moved.size()); // the icons, until Open has them
        std::vector<UpdateNotice::Row> rows;
        for (size_t i = 0; i < moved.size(); i++)
        {
            const Config::MovedRotation& m = moved[i];
            UpdateNotice::Row row;
            row.Degrees = m.Degrees;
            row.Position = m.Position;
            row.Title = m.Game.empty() ? T("All games") : m.Game.substr(5); // without "game:" or "file:"
            if (!m.Game.compare(0, 5, "game:"))
            {
                if (const std::string path = roms.PathOfCode(row.Title); !path.empty())
                {
                    row.Title = library->GameTitle(path, &infos[i]);
                    row.Icon = infos[i].HasIcon ? infos[i].Icon : nullptr;
                }
            }
            rows.push_back(std::move(row));
        }
        // All games first, as they come, then by title.
        std::sort(rows.begin() + (!moved.empty() && moved[0].Game.empty()), rows.end(),
                  [](const UpdateNotice::Row& a, const UpdateNotice::Row& b) { return a.Title < b.Title; });
        LogPrint("notice: the rotation settings have moved, %zu shown\n", rows.size());
        notice.Open(rows);
    };
    // Those of the game whose achievements the library shows.
    auto lookAtAchievements = [&]()
    {
        achievements.LookAt(inGame ? "" : library->AchievementsOf(), DataPath("bios7.bin"));
        if (Achievements::List list; achievements.TakeLook(list))
            library->SetAchievements(std::move(list));
    };

    // The RetroAchievements account's row in the settings.
    auto logIn = [&]()
    {
        std::string name, password;
        if (!AskText(T("RetroAchievements user name"), T("User name"), achievements.GetAccount().Name, 32,
                     TextKind::Latin, name) ||
            !AskText(TF("Password of %s", name.c_str()).c_str(), T("Password"), "", 128, TextKind::Password,
                     password))
            return;
        achievements.LogIn(name, password);
        std::fill(password.begin(), password.end(), '\0');
    };
    auto typeText = [&]()
    {
        const SettingsScreen::TextQuestion ask = settings.AskedText();
        if (std::string text; AskText(ask.Header, ask.Header, ask.Initial, ask.MaxLength, TextKind::Any, text))
            settings.SetText(text);
    };
    auto closeMenu = [&]()
    {
        inMenu = false;
        inSettings = false;
        inGbaPicker = false;
        menu.Close();
        config.Save();
        if (!menuLive)
        {
            audio.Attach(emu.GetNDS());
            audio.ResetRate();
            audio.Prime();
        }
        audio.TakeStats();
        video.TakePresentStats();
        video.SetLatencyActive(true, true);
        frameDelay.Reset();
        emu.TakeRender2DTicks();
        emu.TakeRendererStats();
        Emulator::TakeJITStats();
        perf.Resume();
        // The button that closed the menu does nothing in the game.
        controls.Reset();
        controls.Suppress(input.Held());
        lastFrameEnd = TimeUS();
        lastSwapUS = 0;
        LogPrint("menu: closed after %.1f s\n", (TimeUS() - menuOpenedUS) / 1e6);
    };
    // Saving and loading a state take a moment (a state is about 19 MB): the
    // menu first shows that it is busy for one frame, then does it.
    // So does closing a game, which keeps a state too (Resume.h).
    enum class MenuWork { None, Save, Load, ImportCheats, Close };
    MenuWork menuWork = MenuWork::None;
    int menuWorkSlot = 0;

    // A ROM given as the first argument (nxlink -a, forwarders) starts at
    // once; also one in a zip ("pack.zip|Game.nds").
    if (argc > 1 && argv[1])
    {
        std::string zip, inner;
        if (FileExists(Archive::Split(argv[1], zip, inner) ? zip : argv[1]))
            launchGame(argv[1]);
    }

    // Closing the software from the HOME menu then asks us to exit
    // (appletMainLoop returns false) instead of ending the process at once,
    // so that the save, the settings and the clock are put away first. The
    // system waits up to 15 seconds.
    const bool exitLocked = R_SUCCEEDED(appletLockExit());
    bool quitFromMenu = false;
    AppletHookCookie appletHookCookie;
    appletHook(&appletHookCookie, LogAppletHook, &rumble);

    // Phase 0 of the wireless plan, by hand in config.ini: measurements
    // only, on a thread of its own (NetProbe.h).
    NetProbe netProbe;
    if (config.Extra("debug.net_probe") == "1")
        netProbe.Start(config.Extra("debug.net_probe_host"));
    // Step 0 of the microphone plan, the same way (MicProbe.h).
    MicProbe micProbe;
    if (const std::string mode = config.Extra("debug.mic_probe"); mode == "1" || mode == "blow")
        micProbe.Start(mode);
    // Step 0 of the online features, the same way (OnlineProbe.h). It starts
    // the app again at its end: that run only says so.
    OnlineProbe onlineProbe;
    if (argc > 1 && argv[1] && strcmp(argv[1], OnlineProbe::kRestartArgument) == 0)
        LogPrint("online: started again by the probe\n");
    else if (config.Extra("debug.online_probe") == "1")
        onlineProbe.Start(argc > 0 && argv[0] ? argv[0] : "");

    UpdateNotice notice(font);
    if (config.FromOldFile())
        openNotice(notice);

    // The start after the app replaced itself.
    std::string updateVersion;
    switch (updater.Recover(updateVersion))
    {
    case Updater::Outcome::Installed:
        library->ShowToast(TF("Version %s is installed", updateVersion.c_str()));
        break;
    case Updater::Outcome::PutBack:
        library->ShowNotice(T("The update was not installed"),
                            TF("Version %s did not start. Version %s is in its place again.", updateVersion.c_str(),
                               MELONDS_NX2_VERSION));
        break;
    case Updater::Outcome::None:
        break;
    }
    int menuFramesShown = 0; // of the game list, up to kMenuWorksFrames
    // The USB test link, by hand in config.ini: a PC drives the app over
    // the cable (UsbLink.h, tools/switch2-link.sh).
    UsbLink link;
    if (config.Extra("debug.usb_link") == "1")
    {
        std::string self = argc > 0 && argv[0] ? argv[0] : "";
        if (!self.empty() && self[0] == '/')
            self = "sdmc:" + self;
        if (self.compare(0, 6, "sdmc:/"))
            self = DataPath("melonDS-NX2.nro");
        // Said in the game list: the link keeps the console awake, and the
        // PC at the cable reads and writes the card.
        if (link.Start(self))
            library->SetMessage(T("The USB test link is on (debug.usb_link in config.ini)"));
    }
    bool quitFromLink = false;
    // The link's command that waits for the next frame's picture.
    LinkRequest linkCapture;
    bool linkCaptureWaiting = false;
    // "record": each frame's part of the two screens, kept until all are there.
    LinkRequest linkRecord;
    int linkRecordLeft = 0, linkRecordFrames = 0;
    int linkRecordRect[4] = {}; // x, y, width, height in DS pixels, the bottom screen from y 192
    std::vector<u8> linkRecordData;
    // "autoplay": made-up play through the normal frame loop (UsbPlay.h).
    LinkRequest autoplayRequest;
    MadeUpPlay autoplay(1);
    int autoplayLeft = 0, autoplayFrames = 0, autoplaySlow = 0;
    u64 autoplayStart = 0, autoplayLast = 0, autoplayWorst = 0;
    // A path from the link: "sdmc:/..." as it is, "/..." on the SD card,
    // the others in the library's folder.
    auto linkRomPath = [&](const std::string& p)
    {
        if (!p.compare(0, 6, "sdmc:/"))
            return p;
        if (!p.empty() && p[0] == '/')
            return "sdmc:" + p;
        return library->CurrentDir() + "/" + p;
    };
    // The link's commands for the main loop, one per turn. True when the
    // game started or stopped: the turn then ends, as after the library's
    // Launch.
    auto serveLink = [&]() -> bool
    {
        if (linkCaptureWaiting)
        {
            std::vector<u8> pixels;
            int w = 0, h = 0;
            if (video.TakeCapture(pixels, w, h))
            {
                linkCaptureWaiting = false;
                if (pixels.empty())
                    link.Reply(linkCapture, "error the display could not be read (GL error, see melonDS.log)");
                else
                    link.Reply(linkCapture, "ok display " + std::to_string(w) + " " + std::to_string(h) + " rgba",
                               std::move(pixels));
            }
            return false;
        }
        if (autoplayLeft > 0)
        {
            if (!inGame || inMenu)
            {
                autoplayLeft = 0;
                link.Reply(autoplayRequest, "error the play stopped (the game closed or the menu opened)");
            }
            return false;
        }
        if (linkRecordLeft > 0)
        {
            std::vector<u8> pixels;
            int w = 0, h = 0;
            if (!inGame || !video.ReadScreens(*emu.GetNDS(), pixels, w, h))
            {
                linkRecordLeft = 0;
                linkRecordData = {};
                link.Reply(linkRecord, "error the recording stopped (the game closed or the screens could not be read)");
                return false;
            }
            const int scale = w / 256;
            const int x0 = linkRecordRect[0] * scale, y0 = linkRecordRect[1] * scale;
            const int rw = linkRecordRect[2] * scale, rh = linkRecordRect[3] * scale;
            const size_t frameSize = (size_t)rw * rh * 3;
            if (linkRecordLeft == linkRecordFrames)
            {
                if (frameSize * linkRecordFrames > (1u << 30))
                {
                    linkRecordLeft = 0;
                    link.Reply(linkRecord, "error more than 1 GiB: fewer frames or a smaller part");
                    return false;
                }
                linkRecordData.reserve(frameSize * linkRecordFrames);
            }
            const size_t at = linkRecordData.size();
            linkRecordData.resize(at + frameSize);
            u8* dst = linkRecordData.data() + at;
            for (int y = 0; y < rh; y++)
            {
                const u8* src = pixels.data() + ((size_t)(y0 + y) * w + x0) * 4;
                for (int x = 0; x < rw; x++, src += 4, dst += 3)
                    memcpy(dst, src, 3);
            }
            if (--linkRecordLeft == 0)
            {
                link.Reply(linkRecord, "ok record " + std::to_string(rw) + " " + std::to_string(rh) + " " +
                                           std::to_string(linkRecordFrames) + " rgb", std::move(linkRecordData));
                linkRecordData = {};
            }
            return false;
        }
        LinkRequest req;
        if (!link.TakeRequest(req))
            return false;
        const std::string& cmd = req.Arg(0);
        auto ok = [&](const std::string& text = "") { link.Reply(req, text.empty() ? "ok" : "ok " + text); };
        auto fail = [&](const std::string& text) { link.Reply(req, "error " + text); };
        auto slotPath = [&](const std::string& arg, std::string& path)
        {
            if (arg.empty())
                return false;
            const int slot = atoi(arg.c_str());
            if (arg.find_first_not_of("0123456789") == std::string::npos && slot >= 1 && slot <= SaveStates::kSlots)
                path = emu.ROMPath().empty() ? "" : SaveStates::StatePath(emu.ROMPath(), slot);
            else
                path = linkRomPath(arg);
            return !path.empty();
        };

        if (cmd == "status")
        {
            std::string screen;
            if (!inGame)
                screen = notice.IsOpen() ? "notice" : inGbaPicker ? "gba-list" : inSettings ? "settings" : "library";
            else
                screen = !inMenu ? "game" : inGbaPicker ? "gba-list" : inSettings ? "game-settings" : "menu";
            std::string out = "screen=" + screen + "\n";
            out += "rom=" + (inGame ? (emu.ROMPath().empty() ? std::string("firmware") : emu.ROMPath()) : std::string()) + "\n";
            out += "game_key=" + currentGame + "\n";
            out += "frames=" + std::to_string(link.EmulatedFrameCount()) + "\n";
            out += "renderer=" + (inGame ? emu.RendererLabel() : std::string()) + "\n";
            out += "fast_forward=" + std::to_string(fastForward ? 1 : 0) + "\n";
            out += "library_dir=" + library->CurrentDir() + "\n";
            out += "display=" + std::to_string(video.Width()) + "x" + std::to_string(video.Height()) + " turn " +
                   std::to_string(video.GetDisplay().Turn) + "\n";
            link.Reply(req, "ok", std::vector<u8>(out.begin(), out.end()));
            return false;
        }
        if (cmd == "load" || cmd == "firmware")
        {
            std::string path;
            if (cmd == "load")
            {
                if (req.Arg(1).empty())
                {
                    fail("usage: load ROM (sdmc:/..., /..., or in the library's folder)");
                    return false;
                }
                path = linkRomPath(req.Arg(1));
                std::string zip, inner;
                if (!FileExists(Archive::Split(path, zip, inner) ? zip : path))
                {
                    fail("no file " + path);
                    return false;
                }
            }
            if (notice.IsOpen())
                notice.Close();
            stopGame(true);
            inSettings = false;
            inGbaPicker = false;
            if (cmd == "load")
                startGame(path, false);
            else
                startFirmware();
            if (!inGame)
                fail("it did not start (see melonDS.log)");
            else
            {
                link.ResetEmulatedFrames();
                ok(emu.RendererLabel());
            }
            return true;
        }
        if (cmd == "quit" || cmd == "restart")
        {
            std::string args;
            if (cmd == "restart" && !req.Arg(1).empty())
                args = "\"" + linkRomPath(req.Arg(1)) + "\"";
            link.RequestExit(cmd == "restart", args);
            ok(cmd == "quit" ? "quitting" : "restarting");
            return false;
        }
        if (cmd == "nosave")
        {
            // Until the app starts again.
            if (inGame)
            {
                fail("close the game first");
                return false;
            }
            emu.SetSavesOff();
            applySettings(); // turns the achievements off
            Network::BlockInternet();
            ok("no save, firmware or clock changes are kept, no internet, no achievements, no recent games and no play "
               "time, until the app starts again");
            return false;
        }
        if (cmd == "type")
        {
            TypeForNextAsk(req.Arg(1));
            ok("the next question for a text gets this");
            return false;
        }
        if (cmd == "display")
        {
            linkCapture = req;
            linkCaptureWaiting = true;
            video.RequestCapture();
            return false;
        }
        if (!inGame)
        {
            fail("no game running (load ROM first)");
            return false;
        }
        if (cmd == "close")
        {
            stopGame(true);
            ok();
            return true;
        }
        if (cmd == "reset")
        {
            emu.Reset();
            link.ResetEmulatedFrames();
            ok();
        }
        else if (cmd == "screen")
        {
            std::vector<u8> pixels;
            int w = 0, h = 0;
            if (video.ReadScreens(*emu.GetNDS(), pixels, w, h))
                link.Reply(req, "ok screens " + std::to_string(w) + " " + std::to_string(h) + " rgba", std::move(pixels));
            else
                fail("the screens could not be read (see melonDS.log)");
        }
        else if (cmd == "record")
        {
            // Every frame from the next one on; the game runs slower meanwhile.
            int n[5] = {0, 0, 0, 256, 384};
            for (int i = 0; i < 5; i++)
                if (!req.Arg(i + 1).empty())
                    n[i] = atoi(req.Arg(i + 1).c_str());
            if (inMenu)
                fail("the menu is open (continue closes it)");
            else if (n[0] <= 0 || n[1] < 0 || n[2] < 0 || n[3] <= 0 || n[4] <= 0 || n[1] + n[3] > 256 || n[2] + n[4] > 384)
                fail("usage: record FRAMES [X Y W H], DS pixels of the two screens, 0-255 0-383");
            else
            {
                linkRecord = req;
                linkRecordFrames = linkRecordLeft = n[0];
                std::copy(n + 1, n + 5, linkRecordRect);
            }
        }
        else if (cmd == "autoplay" || cmd == "play")
        {
            const int seed = atoi(req.Arg(1).c_str()), frames = atoi(req.Arg(2).c_str());
            std::string path;
            if (!emu.SavesOff())
                fail("nosave first: made-up play would change the saves");
            else if (inMenu)
                fail("the menu is open (continue closes it)");
            else if (seed <= 0 || frames <= 0 || frames > 36000 || (cmd == "play" && !slotPath(req.Arg(3), path)))
                fail("usage: autoplay SEED FRAMES, play SEED FRAMES STATE");
            else if (cmd == "autoplay")
            {
                autoplayRequest = req;
                autoplay = MadeUpPlay(seed);
                autoplayLeft = autoplayFrames = frames;
                autoplaySlow = 0;
                autoplayWorst = 0;
            }
            else
            {
                std::string text, err;
                if (emu.PlayState(path, seed, frames, text, err))
                    link.Reply(req, "ok play", std::vector<u8>(text.begin(), text.end()));
                else
                    fail(err);
                audio.ResetRate();
            }
        }
        else if (cmd == "savestate" || cmd == "loadstate")
        {
            std::string path, err;
            if (!slotPath(req.Arg(1), path))
                fail("usage: " + cmd + " SLOT (1-" + std::to_string(SaveStates::kSlots) + ", the menu's) or PATH");
            else if (cmd == "savestate")
            {
                std::vector<u8> picture(SaveStates::kThumbWidth * SaveStates::kThumbHeight * 4);
                const bool havePicture = emu.TopScreenRGBA(picture.data()) || video.ReadTopScreen(*emu.GetNDS(), picture.data());
                if (!emu.SaveStateFile(path, err))
                    fail(err);
                else
                {
                    SaveStates::WriteThumb(path, UTCNow(), havePicture ? picture.data() : nullptr);
                    ok(path);
                }
            }
            else if (!emu.LoadStateFile(path, err))
                fail(err);
            else
            {
                audio.ResetRate();
                ok(path);
            }
        }
        else if (cmd == "menu")
        {
            if (!inMenu)
                openMenu();
            ok();
        }
        else if (cmd == "continue")
        {
            if (inMenu)
                closeMenu();
            ok();
        }
        else
            fail("unknown command " + cmd + " (the list: tools/switch2-link.sh)");
        return false;
    };

    LogPrint("startup: done, main loop\n");
    LogSetImmediate(false); // the writer thread from here on (see Log.h)

    while (appletMainLoop())
    {
        if (link.ExitRequested())
        {
            quitFromLink = true;
            break;
        }
        // Local multiplayer's network events, in the menus too (upstream's
        // dummy interface when no session is on: nothing).
        melonDS::MPInterface::Get().Process();
        // The log lines of the internet and of a LAN session, once a second
        // while they are on, and what they have to tell: the internet's start,
        // players that join or leave.
        Network::Tick();
        switch (Network::TakeInternetNotice())
        {
        case Network::InternetNotice::StartFailed:
            showToast(T("The internet connection did not start"));
            break;
        case Network::InternetNotice::NotConnected:
            showToast(T("The Switch is not connected to the internet"));
            break;
        case Network::InternetNotice::None:
            break;
        }
        if (std::string note; Network::TakeLanNotice(note))
        {
            if (inGame)
                showToast(note);
            else
                library->ShowToast(note);
        }
        if (emu.TakeMicFailure())
            showToast(T("The microphone did not open"));
        achievements.Tick();
        settings.SetAccount(achievements.GetAccount());
        if (inMenu && menu.AchievementsState() != achievements.GetGameState())
            menu.SetAchievements(achievements.GetList());
        library->SetHaveAccount(achievements.GetAccount().Now == Achievements::Account::State::LoggedIn);
        lookAtAchievements();
        // One after the other, and not over the menu.
        if (Achievements::Message message;
            inGame && !inMenu && TimeMS() >= toastUntilMS && achievements.TakeMessage(message))
        {
            showToast(message.Text, message.Unlocked ? kUnlockToastMS : kAchievementToastMS);
            if (message.Unlocked)
            {
                unlockCard.Show(message);
                UiSound::Unlock();
            }
        }
        // Not over the menu, which has no such messages: once it is closed.
        if (inGame && !inMenu)
        {
            switch (emu.TakeSaveNotice())
            {
            case Emulator::SaveNotice::Failed:
                showToast(T("The save could not be written; trying again"), kSaveToastMS);
                break;
            case Emulator::SaveNotice::Written:
                showToast(T("The save was written"));
                break;
            case Emulator::SaveNotice::None:
                break;
            }
        }
        if (std::string note; netProbe.TakeNotice(note))
            library->SetMessage(note);
        if (std::string note; micProbe.TakeNotice(note))
            library->SetMessage(note);
        if (std::string note; onlineProbe.TakeNotice(note))
            library->SetMessage(note);
        if (!inGame && onlineProbe.TakeMainPart())
        {
            onlineProbe.Keyboard();
            if (onlineProbe.PrepareRestart())
            {
                quitFromMenu = true;
                break;
            }
        }

        power.Poll();
        if (power.TakeBatteryChange() && inGame)
            applySettings(); // the GPU clock follows the charger

        // Before the input is read, so that the frame shows input that is as
        // fresh as the frame queue allows (see Video::WaitPrevious), and
        // fresher still by the frame delay (see FrameDelay).
        const bool running = inGame && !inMenu;
        const bool behindMenu = inGame && inMenu && menuLive;
        // In a fast room the game answers the other players meanwhile, and
        // the frame's spare time is for waiting for them, not for the delay.
        const bool fastRoom = (running || behindMenu) && Network::InFastSession();
        std::function<void()> meanwhile;
        if (fastRoom && emu.CanPollWireless())
            meanwhile = [&]() { if (emu.CanPollWireless()) emu.PollWireless(); };
        const u64 gpuWaitUS = running || behindMenu ? video.WaitPrevious(!fastForward, meanwhile) : 0;
        const u64 frameStartUS = TimeUS();
        if (inGame && inMenu && !behindMenu)
            video.WaitPrevious(true); // the menu's frames keep the queue as short (PresentPaused)
        const u64 delayUS = running ? frameDelay.Wait(gpuWaitUS, video.HeldBeforeSwap(), delayApplies() && !fastForward && !fastRoom) : 0;
        if (link.Running())
        {
            link.Frame();
            int panelX = 0, panelY = 0;
            const bool panel = link.PanelTouch(panelX, panelY);
            input.SetInjected(link.PadButtons(), panel, panelX, panelY);
        }
        input.Update();
        video.MarkInput();
        const u64 down = input.Down();
        const u64 held = input.Held();

        // Auto-rotate. Not while the game is played by tilting the console
        // (the Motion Pack): the picture then stays as it was, and turns
        // again in the menu. The first reading always counts.
        motion.Update();
        const bool holdTurn = running && motion.OnConsole() && tilt.Known();
        tilt.Update();
        if (!holdTurn)
            autoTurn = tilt.Turn();
        if (tilt.Active() && autoTurn != video.GetDisplay().Turn)
        {
            DisplaySettings display = video.GetDisplay();
            display.Turn = autoTurn;
            video.SetDisplay(display);
        }

        // The game list and the menus turn with the Switch, and so do touch
        // (turnTouch) and, with Turn buttons too, the directions: not while
        // one is held, which may be the one that just changed the position.
        if (!(held & kPadDirections))
            menuTurn = rotateButtons ? video.GetDisplay().Turn : 0;
        auto turnMenus = [&]()
        {
            const int turn = video.GetDisplay().Turn;
            library->SetTurn(turn);
            menu.SetTurn(turn);
            settings.SetTurn(turn, menuTurn);
            gbaPicker.SetTurn(turn);
        };
        auto turnTouch = [&](int& x, int& y)
        {
            View{video.GetDisplay().Turn, (int)UiRender::kWidth, (int)UiRender::kHeight}.FromSurface(x, y);
        };
        turnMenus();

        if (link.Running() && serveLink())
            continue;

        if (!inGame)
        {
            // Touch in the UI's logical pixels.
            int touchX = 0, touchY = 0;
            const bool touching = input.GetTouch((int)UiRender::kWidth, (int)UiRender::kHeight, touchX, touchY) &&
                                  !input.TouchChangedFinger();
            turnTouch(touchX, touchY);

            // Once after an update from 2.0 or before, over the library.
            if (notice.IsOpen())
            {
                if (notice.Update(TurnDirections(down, menuTurn), TurnDirections(held, menuTurn), touching,
                                  (float)touchX, (float)touchY))
                    notice.Close();
                video.PresentUi(ui, [&](UiRender& r)
                {
                    library->Render(r);
                    notice.Render(r);
                });
                continue;
            }

            auto openSettings = [&](const std::string& game, const std::string& title)
            {
                SettingsContext context;
                context.JITAvailable = Emulator::JITAvailable();
                context.ClockAvailable = clock.Cpu.Available();
                context.GpuClockAvailable = clock.Gpu.Available();
                context.Bios = Emulator::CheckBios();
                library->SetBios(context.Bios);
                settings.Open(game, title, context);
                UiSound::SetUnlockLevel(config.Get(SettingId::UnlockSound, game));
                inSettings = true;
            };
            // The category list of all games' settings is the library's
            // Settings page in portrait, and the settings' own screen in
            // landscape.
            auto placeSettings = [&]()
            {
                const bool tall = video.GetDisplay().Turn & 1;
                if (tall && inSettings && settings.AtCategories() && settings.Game().empty())
                {
                    inSettings = false;
                    config.Save();
                    library->ShowSettings(settings.SelectedCategory());
                }
                else if (!tall && !inSettings && library->AtSettings())
                {
                    openSettings("", "");
                    settings.SelectCategory(library->SettingsCategory());
                    library->LeaveSettings();
                }
            };
            placeSettings();

            auto present = [&]()
            {
                turnMenus(); // a setting may have turned them
                placeSettings();
                video.PresentUi(ui, [&](UiRender& r)
                {
                    inSettings ? settings.Render(r) : library->Render(r);
                    if (inGbaPicker)
                        gbaPicker.Render(r);
                });
            };

            // The GBA ROM list, over the settings' GBA game row.
            if (inGbaPicker)
            {
                const GbaPicker::Result result =
                    gbaPicker.Update(TurnDirections(down, menuTurn), TurnDirections(held, menuTurn), touching,
                                     (float)touchX, (float)touchY);
                if (result != GbaPicker::Result::None)
                {
                    inGbaPicker = false;
                    config.SetExtra("gba.lastdir", gbaPicker.CurrentDir());
                    if (result == GbaPicker::Result::Chosen)
                        settings.SetGbaRom(gbaPicker.ChosenPath());
                }
                present();
                continue;
            }

            if (inSettings)
            {
                const SettingsScreen::Action action = settings.Update(down, held, touching, (float)touchX, (float)touchY);
                if (action == SettingsScreen::Action::Changed)
                    applySettings();
                if (action == SettingsScreen::Action::PickGbaRom)
                    openGbaPicker(settings.GbaRom(), library->CurrentDir());
                if (action == SettingsScreen::Action::LogIn)
                    logIn();
                if (action == SettingsScreen::Action::TypeText)
                    typeText();
                if (action == SettingsScreen::Action::LogOut)
                    achievements.LogOut();
                if (action == SettingsScreen::Action::Close)
                {
                    inSettings = false;
                    config.Save();
                }
                present();
                continue;
            }

            Library::Action action = library->Update(TurnDirections(down, menuTurn), TurnDirections(held, menuTurn),
                                                     touching, (float)touchX, (float)touchY);
            if (action == Library::Action::Quit)
            {
                quitFromMenu = true;
                break;
            }
            if (action == Library::Action::Restart)
            {
                updater.PrepareRestart(); // otherwise the homebrew menu comes, which has the new version
                quitFromMenu = true;
                break;
            }
            if (action == Library::Action::OpenSettings)
                openSettings("", "");
            if (action == Library::Action::OpenGameSettings)
                openSettings(library->SettingsGame(), library->SettingsTitle());
            if (action == Library::Action::OpenSettingsCategory)
            {
                openSettings("", "");
                settings.EnterCategory(library->SettingsCategory());
            }
            if (action == Library::Action::AskSearch)
            {
                if (std::string text; AskText(T("Search games"), T("Title or file name"), library->SearchText(), 40,
                                              TextKind::Any, text))
                    library->Search(text);
            }
            if (action == Library::Action::BootFirmware)
                startFirmware();
            if (action == Library::Action::Launch)
            {
                SaveLastDirectory(library->CurrentDir());
                launchGame(library->SelectedPath());
            }
            if (action == Library::Action::Resume || action == Library::Action::StartOver)
            {
                startGame(library->SelectedPath(), action == Library::Action::Resume);
                // Why it did not go on is more to tell.
                if (inGame && !library->AnswerKept().empty() && resumed == (action == Library::Action::Resume))
                    showToast(library->AnswerKept(), kPlaceToastMS);
            }

            if (!inGame)
            {
                lookAtAchievements(); // before the first picture of them
                present();
                // The question to GitHub after the first picture, so that it
                // does not hold up the start.
                if (menuFramesShown < kMenuWorksFrames && ++menuFramesShown == 1)
                    library->CheckForUpdates();
                if (menuFramesShown == kMenuWorksFrames)
                    updater.MenuReached();
            }
            continue;
        }

        if (behindMenu && emu.StopRequested())
            closeMenu(); // the game has ended behind it: told below
        if (inMenu)
        {
            int touchX = 0, touchY = 0;
            const bool touching = input.GetTouch((int)UiRender::kWidth, (int)UiRender::kHeight, touchX, touchY) &&
                                  !input.TouchChangedFinger();
            turnTouch(touchX, touchY);
            auto present = [&]()
            {
                turnMenus(); // a setting may have turned them
                // A frame of the game, which gets none of the menu's buttons.
                const u64 t0 = TimeUS();
                if (behindMenu)
                {
                    emu.SetInput(0xFFF, false, 0, 0);
                    emu.RunFrame(wirelessPace.Room(t0 - frameStartUS));
                    achievements.Frame();
                    if (pacing == Pacing::Vsync)
                        audio.Regulate(gpuWaitUS);
                    audio.Push();
                }
                video.PresentPaused(*emu.GetNDS(), ui, [&](UiRender& r)
                {
                    if (inSettings)
                        settings.Render(r);
                    else if (!inGbaPicker)
                        menu.Render(r);
                    if (inGbaPicker)
                        gbaPicker.Render(r);
                });
                emu.CheckSaveFlush();
                if (behindMenu)
                {
                    if (pacing == Pacing::OldAudio)
                        audio.SyncWait();
                    else
                        audio.CapWait();
                    const u64 t1 = TimeUS();
                    wirelessPace.Frame(t1 - t0);
                    playTimes.Frame(t1);
                }
            };

            if (inGbaPicker)
            {
                const GbaPicker::Result result =
                    gbaPicker.Update(TurnDirections(down, menuTurn), TurnDirections(held, menuTurn), touching,
                                     (float)touchX, (float)touchY);
                if (result != GbaPicker::Result::None)
                {
                    inGbaPicker = false;
                    config.SetExtra("gba.lastdir", gbaPicker.CurrentDir());
                    // From Settings: for the next start, as the other
                    // Emulation settings during a game.
                    if (result == GbaPicker::Result::Chosen && inSettings)
                        settings.SetGbaRom(gbaPicker.ChosenPath());
                    else if (result == GbaPicker::Result::Chosen)
                    {
                        config.SetGbaRom(currentGame, gbaPicker.ChosenPath());
                        applyGba();
                    }
                }
                present();
                continue;
            }

            if (inSettings)
            {
                const SettingsScreen::Action action = settings.Update(down, held, touching, (float)touchX, (float)touchY);
                if (action == SettingsScreen::Action::Changed)
                    applySettings();
                if (action == SettingsScreen::Action::PickGbaRom)
                    openGbaPicker(settings.GbaRom(), emu.ROMPath().empty() ? std::string() : FolderOfROM(emu.ROMPath()));
                if (action == SettingsScreen::Action::LogIn)
                    logIn();
                if (action == SettingsScreen::Action::TypeText)
                    typeText();
                if (action == SettingsScreen::Action::LogOut)
                    achievements.LogOut();
                if (action == SettingsScreen::Action::Close)
                {
                    inSettings = false;
                    config.Save();
                }
                present();
                continue;
            }

            if (menuWork != MenuWork::None)
            {
                const MenuWork work = menuWork;
                const int slot = menuWorkSlot;
                menuWork = MenuWork::None;
                menu.SetBusy("");
                if (work == MenuWork::ImportCheats)
                {
                    std::string message;
                    const bool ok = emu.ImportCheats(message);
                    menu.SetCheats(emu.Cheats());
                    menu.SetMessage(message, !ok);
                    present();
                    continue;
                }
                if (work == MenuWork::Close)
                {
                    stopGame(true);
                    continue;
                }
                const std::string path = SaveStates::StatePath(emu.ROMPath(), slot);
                std::string err;
                if (work == MenuWork::Save)
                {
                    SaveStates::SlotInfo info;
                    info.Picture.resize(SaveStates::kThumbWidth * SaveStates::kThumbHeight * 4);
                    if (!emu.TopScreenRGBA(info.Picture.data()) && !video.ReadTopScreen(*emu.GetNDS(), info.Picture.data()))
                        info.Picture.clear();
                    if (emu.SaveStateFile(path, err))
                    {
                        info.Exists = true;
                        info.SavedAt = UTCNow();
                        if (!SaveStates::WriteThumb(path, info.SavedAt, info.Picture.empty() ? nullptr : info.Picture.data()))
                            LogPrint("save state: cannot write the picture of slot %d\n", slot);
                        menu.SetSlot(slot, info);
                        menu.SetMessage(TF("Saved in slot %d", slot));
                    }
                    else
                    {
                        menu.SetSlot(slot, SaveStates::ReadSlot(emu.ROMPath(), slot)); // as it is on the card
                        menu.SetMessage(TF("Not saved in slot %d: %s", slot, err.c_str()), true);
                    }
                }
                else if (emu.LoadStateFile(path, err))
                {
                    resumed = true;
                    closeMenu();
                    showToast(TF("Loaded slot %d", slot));
                    continue;
                }
                else
                    menu.SetMessage(TF("Could not load slot %d: %s", slot, err.c_str()), true);
                present();
                continue;
            }

            // The Menu hotkey closes the menu as B does; not in its first
            // 0.1 s, when a button of the press that opened it may still
            // bounce (see Controls).
            const u64 menuButtons = config.GetBind(Bind::Menu);
            GameMenu::Action action;
            if (menuFrames < 1000)
                menuFrames++;
            if (menuButtons && menuFrames > 6 && (held & menuButtons) == menuButtons && (down & menuButtons))
                action = GameMenu::Action::Continue;
            else
                action = menu.Update(TurnDirections(down, menuTurn), TurnDirections(held, menuTurn), touching,
                                     (float)touchX, (float)touchY);

            switch (action)
            {
            case GameMenu::Action::Continue:
                closeMenu();
                continue;
            case GameMenu::Action::SaveSlot:
                menuWork = MenuWork::Save;
                menuWorkSlot = menu.Slot();
                menu.SetBusy(TF("Saving in slot %d\xE2\x80\xA6", menuWorkSlot));
                break;
            case GameMenu::Action::LoadSlot:
                menuWork = MenuWork::Load;
                menuWorkSlot = menu.Slot();
                menu.SetBusy(TF("Loading slot %d\xE2\x80\xA6", menuWorkSlot));
                break;
            case GameMenu::Action::DeleteSlot:
            {
                const int slot = menu.Slot();
                if (SaveStates::DeleteSlot(emu.ROMPath(), slot))
                {
                    LogPrint("save state: deleted slot %d\n", slot);
                    menu.SetSlot(slot, SaveStates::SlotInfo());
                    menu.SetMessage(TF("Deleted slot %d", slot));
                }
                else
                    menu.SetMessage(TF("Could not delete slot %d", slot), true);
                break;
            }
            case GameMenu::Action::UndoLoad:
                if (emu.UndoLoad())
                {
                    closeMenu();
                    showToast(T("Load undone"));
                    continue;
                }
                menu.SetMessage(T(emu.WirelessOn() ? "Not during wireless play" : "Could not undo the load"), true);
                break;
            case GameMenu::Action::ToggleLid:
            {
                const bool close = !emu.LidClosed();
                emu.SetLidClosed(close);
                closeMenu();
                showToast(T(close ? "Lid closed: open it from the menu" : "Lid opened"));
                continue;
            }
            case GameMenu::Action::Reset:
                emu.Reset();
                achievements.OnReset();
                closeMenu();
                showToast(T("Reset"));
                continue;
            case GameMenu::Action::CloseGame:
                menuWork = MenuWork::Close;
                menu.SetBusy(T("Closing the game\xE2\x80\xA6"));
                break;
            case GameMenu::Action::OpenSettings:
            {
                SettingsContext context;
                context.JITAvailable = Emulator::JITAvailable();
                context.ClockAvailable = clock.Cpu.Available();
                context.GpuClockAvailable = clock.Gpu.Available();
                context.Bios = Emulator::CheckBios();
                context.InGame = true;
                std::string title;
                if (!currentGame.empty())
                    title = library->GameTitle(emu.ROMPath(), nullptr);
                settings.Open(currentGame, title, context);
                inSettings = true;
                break;
            }
            case GameMenu::Action::SettingsChanged:
                applySettings();
                break;
            case GameMenu::Action::CheatsChanged:
                emu.ApplyCheats();
                if (!emu.SaveCheats())
                    menu.SetMessage(T("The cheat file could not be written"), true);
                break;
            case GameMenu::Action::ImportCheats:
                menuWork = MenuWork::ImportCheats;
                menu.SetBusy(T("Reading usrcheat.dat\xE2\x80\xA6"));
                break;
            case GameMenu::Action::GbaChanged:
                applyGba();
                break;
            case GameMenu::Action::PickGbaRom:
                openGbaPicker(config.GbaRom(currentGame),
                              emu.ROMPath().empty() ? std::string() : FolderOfROM(emu.ROMPath()));
                break;
            case GameMenu::Action::SolarChanged:
                emu.SetSolarLevel(menu.SolarLevel());
                LogPrint("gba: sunlight %d / 10\n", emu.SolarLevel());
                break;
            default:
                break;
            }
            present();
            continue;
        }

        // The buttons: DS keys and hotkeys (Settings > Input, see Controls).
        const ControlsFrame ctl = controls.Update(held);
        if (emu.StopRequested())
        {
            const bool gbaMode = emu.StoppedForGbaMode(), wireless = emu.StoppedForWireless();
            stopGame(false);
            if (wireless)
                library->SetMessage(T("The game was closed: its wireless play in the fast room failed"));
            else if (gbaMode)
                library->SetMessage(T("The GBA game cannot start: melonDS runs DS games only"));
            continue;
        }
        if (ctl.Menu)
        {
            openMenu();
            continue;
        }
        if ((ctl.QuickSave || ctl.QuickLoad) && emu.WirelessOn())
            showToast(T("Not during wireless play"));
        else if (ctl.QuickSave)
            showToast(T(emu.QuickSave() ? "Quick save" : "Quick save failed"));
        else if (ctl.QuickLoad)
        {
            if (!emu.HasQuickState())
                showToast(T("Nothing quick saved yet"));
            else if (emu.QuickLoad())
            {
                showToast(T("Quick load"));
                audio.ResetRate();
            }
            else
                showToast(T("Quick load failed"));
        }
        emu.SetMicBlow(ctl.Mic);
        emu.SetGuitarKeys(ctl.GuitarKeys);
        if ((ctl.SunUp || ctl.SunDown) && emu.SolarLevel() >= 0)
        {
            emu.SetSolarLevel(emu.SolarLevel() + (ctl.SunUp ? 1 : -1));
            showToast(TF("Sunlight %d / 10", emu.SolarLevel()));
        }
        // Not while the game's wireless is on in a fast room: the others play
        // at their own speed, and the rounds are exchanged at the host's.
        bool wantFast = ctl.FastForward;
        const bool fastRefused = wantFast && Network::InFastSession() && emu.WirelessOn();
        if (fastRefused)
        {
            wantFast = false;
            controls.StopFastForward();
        }
        if (wantFast != fastForward)
        {
            fastForward = wantFast;
            if (fastForward)
            {
                startFastForward();
                toastUntilMS = 0; // the speed takes an older message's place
            }
            else
            {
                endFastForward();
                audio.ResetRate();
                showToast(T(fastRefused ? "Not during wireless play" : "Normal speed"));
            }
        }
        else if (fastForward)
            measureFastForward(); // where it started in the loop: whole turns only
        else if (fastRefused && !fastWasRefused)
            showToast(T("Not during wireless play")); // once for each press
        fastWasRefused = fastRefused;

        const DisplaySettings& shown = video.GetDisplay();
        const int buttonRotation = rotateButtons ? (shown.Turn + (int)shown.Rotation) % 4 : 0;
        u32 keys = RotateDSKeys(ctl.DSKeys, buttonRotation);

        int touchX = 0, touchY = 0;
        bool touching = input.GetTouch(video.Width(), video.Height(), touchX, touchY) &&
                        video.MapTouch(touchX, touchY);
        if (stickPointer)
        {
            float stickX = 0, stickY = 0;
            input.GetRightStick(stickX, stickY);
            stickY = -stickY; // down
            // On the console held turned, the stick is turned as well.
            if (input.Attached())
                View{shown.Turn}.DirectionFromSurface(stickX, stickY);
            touchPointer.Update(stickX, stickY, ctl.PointerTouch, touching, video.BottomScreen(), TimeUS());
            touching = touching || touchPointer.Touching(touchX, touchY);
        }

        // The DS is held as its picture is seen: turned with the console and
        // by Game rotation. A controller is held the same way as ever.
        if (motion.Active())
            emu.SetMotion(motion.Reading((motion.OnConsole() ? shown.Turn : 0) + (int)shown.Rotation));
        if (link.Running())
            link.ApplyDS(keys, touching, touchX, touchY);
        if (autoplayLeft > 0)
        {
            autoplay.Next(keys, touching, touchX, touchY);
            const u64 now = TimeUS();
            if (autoplayLeft == autoplayFrames)
                autoplayStart = now;
            else
            {
                autoplayWorst = std::max(autoplayWorst, now - autoplayLast);
                autoplaySlow += now - autoplayLast > 25000;
            }
            autoplayLast = now;
            if (--autoplayLeft == 0)
            {
                char text[160];
                const double seconds = (now - autoplayStart) / 1000000.0;
                snprintf(text, sizeof(text), "ok autoplay %d frames %.2f fps, over 25 ms %d, worst %.1f ms", autoplayFrames,
                         seconds > 0 ? (autoplayFrames - 1) / seconds : 0.0, autoplaySlow, autoplayWorst / 1000.0);
                link.Reply(autoplayRequest, text);
            }
        }

        // One frame, timed by stage (see FrameTiming in Perf.h). With
        // fast-forward, several (2, 3, 4, or for kFastForwardBudgetUS), and
        // the loop does not wait for the screen: the swap then holds it only
        // when it runs ahead of the refresh, which keeps fixed speeds exact.
        const u64 waitBefore = MainThreadWaitTicks();
        const u64 t0 = TimeUS();
        emu.SetInput(keys, touching, touchX, touchY);
        emu.RunFrame(fastRoom && !fastForward ? wirelessPace.Room(t0 - frameStartUS) : 0);
        achievements.Frame();
        int framesRun = 1;
        if (fastForward)
        {
            while (!emu.StopRequested() &&
                   (fastForwardFrames ? framesRun < fastForwardFrames : TimeUS() - t0 < kFastForwardBudgetUS))
            {
                emu.RunFrame();
                achievements.Frame();
                framesRun++;
            }
            ffEmulated += framesRun;
            ffShown++;
        }
        link.AddEmulatedFrames(framesRun);
        const u64 t1 = TimeUS();
        // The Rumble Pak's motor moved this frame: a frame of vibration.
        rumble.Set(emu.TakeRumble() ? rumbleAmplitude : 0.f);
        const u64 waitTicks = MainThreadWaitTicks() - waitBefore;
        const u64 render2DTicks = emu.TakeRender2DTicks();
        if (fastForward)
            audio.PushTrimmed();
        else
        {
            if (pacing == Pacing::Vsync)
                audio.Regulate(lastSwapUS + gpuWaitUS);
            audio.Push();
        }

        // Turned, or with another layout, it has other room.
        if (showOverlay && video.GetOverlayRoom() != overlayRoom)
            drawOverlay();
        const Canvas* frameOverlay = showOverlay ? &overlay : nullptr;
        u64 syncUS = 0;
        if (pacing == Pacing::Smooth && !fastForward)
        {
            // Wait first, then show the frame, so that frames appear at even
            // intervals however long each one took to emulate.
            const u64 s0 = TimeUS();
            audio.Pace();
            syncUS = TimeUS() - s0;
            video.PresentEmulator(*emu.GetNDS(), frameOverlay, overlayChanged, &ui, drawOverGame);
        }
        else
        {
            video.PresentEmulator(*emu.GetNDS(), frameOverlay, overlayChanged, &ui, drawOverGame);
            if ((pacing == Pacing::OldAudio || pacing == Pacing::Vsync) && !fastForward)
            {
                // Vsync: only when the queue is far past its target.
                const u64 s0 = TimeUS();
                if (pacing == Pacing::OldAudio)
                    audio.SyncWait();
                else
                    audio.CapWait();
                syncUS = TimeUS() - s0;
            }
        }
        overlayChanged = false;
        const u64 t3 = TimeUS();
        emu.CheckSaveFlush();
        const u64 t4 = TimeUS();

        FrameTiming timing;
        timing.Emulate = t1 - t0;
        timing.Render2D = armTicksToNs(render2DTicks) / 1000;
        timing.Wait3D = armTicksToNs(waitTicks) / 1000;
        timing.Draw = video.LastDrawUS();
        timing.Swap = video.LastSwapUS();
        timing.GpuWait = gpuWaitUS;
        timing.Delay = delayUS;
        timing.Sync = syncUS;
        timing.Save = t4 - t3;
        timing.Total = t4 - lastFrameEnd;
        timing.AudioWaiting = audio.Waiting();
        lastFrameEnd = t4;
        lastSwapUS = timing.Swap;
        if (fastRoom)
        {
            wirelessPace.Frame(t4 - t0);
            if (emu.WirelessRefused() && !wirelessRefused)
            {
                wirelessRefused = true;
                showToast(T("This game's wireless does not work in a fast room: use a PC-compatible room"), kSaveToastMS);
            }
        }
        gameFrames += framesRun;
        playTimes.Frame(t4);
        perf.AddFrame(timing);

        if (perf.ReportDue())
        {
            const u32 cpuMHz = clock.Cpu.Check();
            perf.SetClock(cpuMHz, clock.Cpu.IsMax());
            perf.SetGpuClock(clock.Gpu.Check(), clock.Gpu.IsMax());
            report();
            power.Report(cpuMHz);
            perf.SetPower(power.OverlayText());
            drawOverlay();
        }
    }

    // The shutdown is logged step by step and written at once, not by the
    // writer thread every 250 ms, so that after a crash here the last line
    // in the log names the step that did not finish (it found the crash in
    // eglDestroyContext after capture read-backs, 2026-12-07, see
    // GPU_OpenGL.cpp). The writes add about 60 ms.
    LogSetImmediate(true);
    LogPrint("exit: %s\n", quitFromLink ? "asked over the USB link"
                            : quitFromMenu ? "from the menu" : "asked by the system (closed from the HOME menu)");
    ExitTrace trace;
    trace.Step("stop the game");
    stopGame(true);
    rumble.Stop();
    trace.Step("motion sensors");
    motion.SetActive(false, false);
    tilt.Shutdown();
    trace.Step("stop the probes");
    micProbe.Stop();
    onlineProbe.Stop();
    netProbe.Stop(); // its sockets and services closed: hbloader reuses the process
    trace.Step("achievements");
    achievements.Stop(); // may take a few seconds for one that was just unlocked
    trace.Step("release notes");
    releases.Stop(); // the same
    trace.Step("update");
    updater.Stop();
    trace.Step("usb link");
    link.Stop(); // the next program may start its own USB device
    trace.Step("network");
    Network::Shutdown();
    trace.Step("save the settings");
    config.Save();
    trace.Step("JIT code memory");
    Emulator::ShutdownJIT(); // the code memory outlives each console; hbloader reuses the process
    trace.Step("clocks");
    clock.Shutdown(); // back to the rates before, for the next program
    trace.Step("power");
    power.Shutdown();
    trace.Step("audio");
    audio.Shutdown();
    trace.Step("ROM list");
    roms.Stop();
    trace.Step("in-game menu");
    menu.Close();
    notice.Close();
    trace.Step("library");
    library.reset();
    trace.Step("fonts");
    font.Shutdown();
    trace.Step("interface");
    ui.Shutdown();
    trace.Step("video");
    video.Shutdown();
    trace.Step("applet hook");
    appletUnhook(&appletHookCookie);
    trace.Done();
    link.FinishExit(); // the next program, when the link asked to restart
    LogPrint("exiting\n");
    LogShutdown();
    CloseStdio();
    if (exitLocked)
        appletUnlockExit();
    return 0;
}

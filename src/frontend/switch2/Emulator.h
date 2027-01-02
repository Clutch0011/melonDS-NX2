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

#ifndef SWITCH2_EMULATOR_H
#define SWITCH2_EMULATOR_H

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <switch/types.h>
#include "Config.h"
#include "Platform.h"
#include "Microphone.h"
#include "UserInfo.h"

namespace melonDS { class NDS; class Savestate; class ARCodeFile; class Firmware; namespace NDSCart { class CartCommon; } }

namespace Switch2
{

// The console's frame rate (33513982 Hz / 560190 cycles per frame), and the
// rate the emulator runs at: that of the screen, as the Qt frontend's
// default "Target FPS" does.
constexpr double kDSFrameRate = 59.8260982880808;
constexpr double kTargetFrameRate = 60.0;

// The SPU output skew that makes 60 frames one second of sound. Audio::Regulate
// adjusts the rate around it.
constexpr double kBaseOutputSkew = kTargetFrameRate / kDSFrameRate;

class SaveManager;
class TimedSoftRenderer;
class TimedGLRenderer;

// The core's renderers. The OpenGL one draws with the frontend's GL context
// (Video), on the emulation thread. The core's compute shader 3D renderer is
// not offered (too slow on this GPU, Logs 25-29).
enum class RendererKind
{
    Software,
    OpenGL, // GLRenderer: 2D and classic 3D on the GPU
};
const char* RendererKindName(RendererKind kind);

// What goes into the DS's GBA slot: Config's GbaSlot (with the add-on for
// Auto) and GbaRom.
struct GbaSlotOptions
{
    int Kind = kGbaNone; // a GbaSlotChoice, but never kGbaAuto
    std::string RomPath; // the GBA ROM, for kGbaGame (a zip member too)
    bool operator==(const GbaSlotOptions& o) const { return Kind == o.Kind && RomPath == o.RomPath; }
};

// How the next console is made (the Emulation settings and the renderer).
struct BootOptions
{
    bool DSi = false;        // a DSi instead of a DS
    bool DirectBoot = true;  // start the game at once, not through the firmware's menu
    bool JIT = true;
    int JITBlockSize = 32;
    bool JITBranch = true;
    bool JITLiteral = true;
    RendererKind Renderer = RendererKind::Software;
    int RenderScale = 1;         // OpenGL: 1 to 4 times the DS's resolution
    bool BetterPolygons = false; // OpenGL: improved polygon splitting
    bool EdgeMarking = false;    // OpenGL: the outlines a game asks for
    // Wi-Fi: this console's MAC address (config wifi.mac, made once per
    // console), for the built-in firmware and for a dumped one too, so that
    // the same firmware.bin on a PC and here gives two MACs; a dump keeps its
    // own with DumpMac (config wifi.dump_mac = on).
    std::array<u8, 6> Mac = {0x00, 0x09, 0xBF, 0x11, 0x22, 0x33};
    bool DumpMac = false;
    // The DS's user: a firmware file keeps its own for what is left open.
    UserInfo User;
    // The GBA slot (a DS only: the DSi has none).
    GbaSlotOptions Gba;
    // In a fast room, whose games play as on a DS (WMService): a DS for a
    // game that is not for the DSi only.
    bool FastRoom = false;
};

// Where the OpenGL renderer's time on the emulation thread went since the
// last Emulator::TakeRendererStats(), in system ticks. Its GPU time is not
// in here: the GL calls only queue work.
struct RendererStats
{
    bool GL = false;      // an OpenGL renderer is in use (else all zero)
    u32 Frames = 0;       // VBlanks
    u64 Ticks2D = 0;      // DrawScanline and DrawSprites (2D layers, sprites)
    u64 TicksScreen = 0;  // VBlank: the final pass that composes the screens, display capture
    u64 Ticks3D = 0;      // starting, finishing and restarting the 3D frame
    u64 TicksCapture = 0; // SyncVRAMCapture: reading a display capture back for the game (glReadPixels)
    u64 CaptureMaxTicks = 0;
    u32 CaptureSyncs = 0;
    // The read-backs in two steps, without waiting for the GPU between them
    // (StartCaptureRead, FinishCaptureRead): in the three above too.
    u32 CapturesAhead = 0;
    u64 TicksCaptureStart = 0;
    u64 TicksCaptureFinish = 0;
    // The early flush (see TimedGLRenderer): the glFlush calls after the
    // final pass and after the 3D start, and their time (in the totals above
    // too, as TakeRender2DTicks).
    u32 Flushes = 0;
    u64 TicksFlush = 0;
    // The emulation time left in the frame after the final pass and after the
    // 3D start, up to the end of RunFrame: how far ahead of the swap the
    // early flush lets the GPU start. LeadFrames frames.
    u32 LeadFrames = 0;
    u64 LeadScreenTicks = 0;
    u64 Lead3DTicks = 0;
};

// The BIOS, firmware and NAND files in the data folder.
struct BiosStatus
{
    // bios9.bin and bios7.bin with the right sizes.
    bool DSBios = false;
    // firmware.bin: its size (0 if missing or of a wrong size), the console
    // type in its header and whether it can boot (a DS or DS Lite dump; the
    // 128 KB DS-mode firmware of a DSi or 3DS cannot).
    u32 FirmwareSize = 0;
    u8 FirmwareConsole = 0;
    bool FirmwareBootable = false;
    // The DSi BIOS (64 KB each), firmware (128 KB) and NAND.
    bool DSiBios = false;
    bool DSiFirmware = false;
    bool DSiNand = false;
    // Their file names: the one found, or the name a DSi dump with dumpTool
    // gives the file when it is missing. The names this port used before
    // (dsibios9.bin, dsibios7.bin, dsifirmware.bin, dsinand.bin) also work.
    const char* DSiBios9File = "bios9i.bin";
    const char* DSiBios7File = "bios7i.bin";
    const char* DSiFirmwareFile = "dsfirmware.bin";
    const char* DSiNandFile = "nand.bin";

    // The console uses the files instead of FreeBIOS and a generated firmware.
    bool DSExternal() const { return DSBios && FirmwareSize != 0; }
    bool DSiExternal() const { return DSiBios && DSiFirmware; }
    // The firmware's menu can start (Boot firmware, Boot directly off).
    bool CanBootFirmware(bool dsi) const
    {
        return dsi ? (DSiExternal() && DSiNand) : (DSExternal() && FirmwareBootable);
    }
    // What is missing for that, for the settings and the firmware page.
    std::string Missing(bool dsi) const;
    // "DS Lite", "DSi"... from the firmware's header.
    static const char* ConsoleName(u8 type);
    // firmware.bin's size and console ("512 KB, DS Lite", "128 KB, DSi,
    // cannot boot"). Not shown for now (2026-11-27: the screens show only
    // found / missing until the console types cover every dump); kept for
    // when they do.
    std::string FirmwareDescription() const;
};

// What the JIT's code memory did since the last Emulator::TakeJITStats().
struct JITStats
{
    bool Available = false; // built with the JIT
    u64 Publishes = 0;      // requests to kaiHEN (one per compiled block, about)
    u64 Bytes = 0;
    u64 TotalUS = 0;
    u64 MaxUS = 0;
    u32 Failures = 0;
};

// Owns the emulated console and its save file. All methods run on the main
// (emulation) thread; the core calls the On* methods through Platform.cpp.
// The save file itself is written by SaveManager's thread.
class Emulator
{
public:
    Emulator(); // out of line, where SaveManager is a complete type
    ~Emulator();

    // Loads a DS ROM and starts it. On failure, returns false and sets err,
    // and nothing is loaded. path may name a ROM in a zip (Archive.h);
    // progress (when set) is then called while it is unzipped, with the
    // zip's bytes read so far and in all.
    using LoadProgress = std::function<void(u64 done, u64 total)>;
    bool LoadROM(const std::string& path, double audioSampleRate, const BootOptions& options, std::string& err,
                 const LoadProgress& progress = {});

    // Starts the firmware's menu without a cartridge (needs the BIOS and
    // firmware files, see BiosStatus::CanBootFirmware).
    bool BootFirmware(double audioSampleRate, const BootOptions& options, std::string& err);

    // Looks at the files in the data folder.
    static BiosStatus CheckBios();
    // Once at startup, before CheckBios(): puts back a firmware file whose last
    // write was cut off (RecoverFile).
    static void RecoverFirmwareFiles();
    // The nickname in firmware.bin's user settings (UTF-8), "" without one.
    static std::string FirmwareNickname();

    // Writes the save and destroys the console.
    void Unload();

    bool IsLoaded() const { return NDS != nullptr; }
    melonDS::NDS* GetNDS() { return NDS.get(); }
    // The ROM file of the game, empty for the firmware.
    const std::string& ROMPath() const { return RomPath; }
    // What RetroAchievements may know the game by, most likely first
    // (Achievements::HashROM). Empty for the firmware and in DSi mode.
    const std::vector<std::string>& RomHashes() const { return Hashes; }

    // Starts the console again, as turning a DS off and on (with the same
    // console and settings; the save file stays).
    void Reset();

    // The DS's lid. Closing it puts most games to sleep.
    void SetLidClosed(bool closed);
    bool LidClosed() const;

    // keyMask is active-low, in melonDS's order (bit 0 = A ... bit 11 = Y).
    void SetInput(u32 keyMask, bool touching, int touchX, int touchY);
    // waitUS: in a fast room, until how long from now the frame may wait for
    // the other players (0: not at all).
    void RunFrame(melonDS::u64 waitUS = 0);
    // In a fast room, while the loop waits for the screen: what the other
    // players sent is taken, and the game's next round goes out. Can: there
    // is something for it to do.
    bool CanPollWireless() const;
    void PollWireless();
    // The game plays in a fast room now: no states are made or loaded then,
    // as the others have a part of it.
    bool WirelessOn() const;
    // The game's wireless library is not one that a fast room knows.
    bool WirelessRefused() const;

    // Time the renderer spent on this thread since the last call, in system
    // ticks: for the software renderer, drawing scanlines without its waits
    // for the 3D thread; for the OpenGL ones, all their work (2D, 3D, the
    // final pass, capture read-backs).
    u64 TakeRender2DTicks();
    RendererStats TakeRendererStats();


    // The renderer the current console uses, and its scale (1 for software).
    // When the chosen OpenGL renderer could not start, the console uses the
    // software one and RendererNote says so (empty otherwise).
    RendererKind Renderer() const { return RendererInUse; }
    int RenderScale() const { return RendererScale; }
    const std::string& RendererNote() const { return RendererMessage; }
    // "software", "opengl 2x": for the statistics.
    std::string RendererLabel() const;

    // Hands the save changes of this frame to the save writer thread
    // (SaveManager::CheckFlush). Call once per frame.
    void CheckSaveFlush();

    // The JIT recompiler (without fast memory, which kaiHEN cannot support).
    // Chosen in the settings, for the next console: never switched while a
    // game runs. JITEnabled tells whether the current console uses it.
    static bool JITAvailable();
    bool JITEnabled() const { return UseJIT; }
    bool IsDSi() const { return ConsoleDSi; }
    static JITStats TakeJITStats();

    // Frees the JIT's code memory. Call once at exit, after Unload().
    static void ShutdownJIT();

    // A state of the console in memory (the quick slot), for this game only.
    bool QuickSave();
    bool QuickLoad();
    bool HasQuickState() const { return QuickState != nullptr; }

    // For the USB test link. SetSavesOff: the game's writes to its save, the
    // GBA slot's save, the firmware and the clock are not kept, until the app
    // ends. PlayState: loads a state and runs frames of made-up play (UsbPlay.h)
    // at once, without the Switch's clock, picture or sound, as the PC harness
    // does; text gets a hash of both screens for each frame (software renderer).
    void SetSavesOff() { NoSaves = true; }
    bool SavesOff() const { return NoSaves; }
    bool PlayState(const std::string& path, int seed, int frames, std::string& text, std::string& err);

    // A state of the console in a file (the save state slots), in the Qt
    // frontend's format. Saving writes a temporary file first, so that the
    // old state survives a failed write. On failure they return false and
    // set err.
    bool SaveStateFile(const std::string& path, std::string& err);
    bool LoadStateFile(const std::string& path, std::string& err);
    // The console as it is now, with the achievements' progress. Null if it
    // could not be made.
    std::unique_ptr<melonDS::Savestate> MakeState();
    // Goes on where a game was closed (Resume.h), before its first frame. As
    // LoadStateFile, but there is nothing to undo, and the save file, which
    // must be the one the state was made with, is not written again.
    bool LoadPlace(const std::string& path, std::string& err);
    // Tells whether two ROMs are the same to a state (0 without a cartridge).
    u32 CartChecksum() const;
    // Loading a state (from a file or the quick slot) first keeps the
    // console's state in memory, to go back to with UndoLoad.
    bool CanUndoLoad() const { return UndoState != nullptr; }
    bool UndoLoad();
    // How far the game's achievements are, which every state keeps as well.
    // save: as it is now, empty when there is nothing to keep. load: after a
    // state took the console's place, with what it kept, or null. A state
    // that does not load leaves it alone.
    void SetProgressCalls(std::function<std::vector<u8>()> save, std::function<void(const u8*, u32)> load)
    {
        ProgressToKeep = std::move(save);
        ProgressKept = std::move(load);
    }

    // The top screen's last picture, 256x192 RGBA (alpha 255), for the save
    // state thumbnails. False without a picture, and with an OpenGL renderer,
    // whose picture is in a texture (Video::ReadTopScreen).
    bool TopScreenRGBA(u8* out) const;

    // The game's Action Replay codes, from its .mch file (read when the game
    // starts; null for the firmware). The menu changes the codes' Enabled
    // flags, then calls ApplyCheats, and SaveCheats to keep them.
    melonDS::ARCodeFile* Cheats() { return CheatFile.get(); }
    const std::string& CheatPath() const { return CheatFilePath; }
    // Whether the codes run (Settings > Emulation > Cheats).
    void SetCheatsEnabled(bool on);
    bool CheatsEnabled() const { return CheatsOn; }
    void ApplyCheats();
    bool SaveCheats();
    // Reads this game's codes from usrcheat.dat, the cheat database of
    // flashcarts (the first of CheatDatabasePaths), into
    // the .mch file in place of the codes there, and saves it, as the cheat
    // import of melonDS on PC: the entry with the game code and the ROM's
    // checksum, or the first with the game code (another version). Cheats()
    // may be a new file afterwards. message says what happened.
    bool ImportCheats(std::string& message);
    // Where ImportCheats looks for usrcheat.dat, in order.
    static std::vector<std::string> CheatDatabasePaths(const std::string& romPath);

    // What the DS's microphone hears (Settings > Audio > Microphone).
    // Switch: the Switch's microphone while the game uses the DS's, as the
    // Qt frontend's external microphone. Blow: only the blowing hotkey, as
    // before. Off: nothing.
    enum class MicMode
    {
        Switch,
        Blow,
        Off,
    };
    void SetMicMode(MicMode mode);
    // While on (the hotkey is held), the microphone hears the sound of
    // blowing (mic_blow.h) in place of the Switch's microphone, which takes
    // a long blow away (its noise suppression); not with MicMode::Off.
    void SetMicBlow(bool on) { MicBlow = on; }
    // True once after the Switch's microphone did not open.
    bool TakeMicFailure() { return HostMic.TakeFailure(); }

    // The writing of the game's save, and of the GBA game's in the slot: when
    // it starts to fail (it is tried again every two seconds), and when it
    // works again. Each once.
    enum class SaveNotice
    {
        None,
        Failed,
        Written,
    };
    SaveNotice TakeSaveNotice();
    // The save files whose last changes were lost since the last call: they
    // could not be written when the game ended or the GBA game was taken out.
    std::vector<std::string> TakeLostSaves() { return std::exchange(LostSaves, {}); }

    // The GBA slot, as the Qt frontend's Cart menu (a DS only: the DSi has
    // none). InsertGba takes out what is there and puts the cartridge of
    // gba in: a GBA game (its save, the .sav next to its ROM, kept up to date
    // with a copy of the file as it was, .sav.bak, made before the first
    // write of each game session), or an add-on. The game sees it at once;
    // most games look at the slot only when they start (Reset). On failure
    // it returns false, sets err, and the slot is empty.
    bool InsertGba(const GbaSlotOptions& gba, std::string& err);
    void EjectGba();
    bool HasGbaSlot() const { return NDS && !ConsoleDSi; }
    // What is in the slot (Kind 0 when empty), and the GBA game's title and
    // game code ("POKEMON FIRE (BPRE)"; empty for the add-ons).
    const GbaSlotOptions& InsertedGba() const { return GbaInserted; }
    const std::string& GbaTitle() const { return GbaGameTitle; }
    // A note for the player about the GBA slot when the console started
    // (its cartridge could not be put in), once.
    std::string TakeGbaNote() { return std::move(GbaNote); }
    // The light on a solar sensor in the slot (Boktai and its add-on), 0 to
    // 10; -1 without one.
    int SolarLevel() const;
    void SetSolarLevel(int level);
    // The Guitar Grip's buttons held this frame: bit 0 green, 1 red,
    // 2 yellow, 3 blue.
    void SetGuitarKeys(u32 keys) { GuitarKeys = keys; }
    bool GuitarGripInserted() const;
    // What the Motion Pack or Motion Pak in the slot measures from now on
    // (Motion::Reading).
    void SetMotion(const std::array<float, 6>& motion) { MotionValues = motion; }
    bool MotionPakInserted() const;
    // The Rumble Pak: whether its motor moved since the last call (each
    // move is a pulse of about a frame, see OnRumbleStart).
    bool TakeRumble();

    // True once the console asked to stop (power off, error).
    bool StopRequested() const { return Stopped; }
    // Why, when it was the game choosing the GBA mode in the DS menu (which
    // melonDS does not emulate).
    bool StoppedForGbaMode() const { return StopReasonGba; }
    // Or its wireless play in a fast room, which could not go on.
    bool StoppedForWireless() const { return StopReasonWireless; }

    void OnSaveWrite(const u8* data, u32 length, u32 writeOffset, u32 writeLength);
    // The GBA slot's add-ons and save (Platform::WriteGBASave, Addon_*).
    void OnGbaSaveWrite(const u8* data, u32 length, u32 writeOffset, u32 writeLength);
    void OnRumbleStart(u32 ms);
    void OnRumbleStop();
    bool OnAddonKey(int key) const;
    float OnMotionQuery(int type);
    // The game wrote the firmware (Platform::WriteFirmware): kept as the
    // Qt frontend keeps it, a dump whole in its file, the built-in
    // firmware's Wi-Fi settings in wfcsettings.bin.
    void OnFirmwareWrite(const melonDS::Firmware& firmware, u32 writeOffset, u32 writeLength);
    void OnStop(melonDS::Platform::StopReason reason);
    // The game opened / closed the DS's microphone (Platform::Mic_Start,
    // Mic_Stop), and its samples (Platform::Mic_ReadInput).
    void OnMicStart();
    void OnMicStop();
    int OnMicRead(s16* data, int maxLength);
    // The game set the DS clock (Platform::WriteDateTime).
    void OnRTCWrite(int year, int month, int day, int hour, int minute, int second);

private:
    // Puts a state into the console, keeping the current one for UndoLoad;
    // goes back to the current one if the state does not load.
    bool LoadStateBuffer(void* data, u32 length, const char* what);
    void ProgressFrom(const void* state, u32 length);
    void LoadCheatFile();
    // The hash of the cartridge's ROM with its secure area decrypted.
    std::string HashDecrypted();

    // The MAC address, the Wi-Fi settings and the user of the DS (BootOptions)
    // into the firmware the console is made with.
    void PrepareFirmware(melonDS::Firmware& firmware, bool generated, const BootOptions& options);
    // Makes the console (and puts the cartridge in, when there is one).
    bool CreateConsole(double audioSampleRate, const BootOptions& options,
                       std::unique_ptr<melonDS::NDSCart::CartCommon> cart, std::string& err);

    // The DS clock (RTC) shows the Switch's local time plus RTCOffset seconds,
    // which the game changes by setting the clock (kept in rtc_offset.txt).
    // The RTC's other registers are kept in rtc.bin, as in the Qt frontend.
    void LoadRTC();
    void SaveRTC();
    void InitHostClock();
    bool HostLocalSeconds(s64& out) const;
    // Before each frame: puts the RTC back on the Switch's time when it is
    // behind it (after a pause) or more than a second ahead. force: always.
    void SyncRTC(bool force);

    // Puts the GBA slot's cartridge of the options in, at the start (a note
    // for the player when it cannot).
    void InsertBootGba(const BootOptions& options);

    // Puts the renderer of the options into the console (software when an
    // OpenGL one cannot start).
    void CreateRenderer(const BootOptions& options);

    std::unique_ptr<melonDS::NDS> NDS;
    TimedSoftRenderer* TimedRenderer = nullptr; // owned by NDS, one of these two
    TimedGLRenderer* TimedGL = nullptr;
    RendererKind RendererInUse = RendererKind::Software;
    int RendererScale = 1;
    std::string RendererMessage;

    std::unique_ptr<SaveManager> Save;
    // The GBA slot: what is in it, and the GBA game's save.
    GbaSlotOptions GbaInserted;
    std::string GbaGameTitle;
    std::string GbaNote;
    std::unique_ptr<SaveManager> GbaSave;
    // Ends save, which goes into LostSaves if its last changes could not be
    // written.
    void CloseSave(std::unique_ptr<SaveManager>& save);
    std::vector<std::string> LostSaves; // file names
    bool SaveFailureTold = false;       // by TakeSaveNotice
    u32 GuitarKeys = 0;
    // By Platform::MotionQueryType: a DS lying still, as the Qt frontend
    // without a sensor.
    static constexpr std::array<float, 6> kMotionAtRest = {0.f, 0.f, 9.80665f, 0.f, 0.f, 0.f};
    std::array<float, 6> MotionValues = kMotionAtRest;
    bool MotionRead = false; // the game has read the pak since it was put in
    bool RumbleMoved = false;
    bool StopReasonGba = false;
    bool StopReasonWireless = false;
    // Made at the first firmware write of a console (few games write).
    std::unique_ptr<SaveManager> FirmwareSave;
    std::string FirmwarePath; // where the console's firmware is kept
    std::unique_ptr<OwnFirmwareData> FileOwn; // of a firmware file; null with the built-in one

    bool Stopped = false;
    bool NoSaves = false; // SetSavesOff
    std::string RomPath;
    std::vector<std::string> Hashes;
    bool DirectBooted = false;
    std::unique_ptr<melonDS::Savestate> QuickState;
    std::unique_ptr<melonDS::Savestate> UndoState;
    std::function<std::vector<u8>()> ProgressToKeep;
    std::function<void(const u8*, u32)> ProgressKept;
    std::unique_ptr<melonDS::ARCodeFile> CheatFile;
    std::string CheatFilePath;
    bool CheatsOn = false;
    bool MicBlow = false;
    int MicPos = 0;
    MicMode MicInput = MicMode::Switch;
    bool MicOpen = false; // the game uses the DS's microphone
    Microphone HostMic;
    bool UseJIT = false;
    bool ConsoleDSi = false;

    bool HostClockOK = false;
    s32 TimeZoneOffset = 0;   // seconds from UTC, read at LoadROM
    bool RTCOffsetLoaded = false;
    bool RTCOffsetChanged = false;
    s64 RTCOffset = 0;        // DS clock minus the Switch's local time, seconds
    u32 RTCCatchUps = 0;      // corrections forward (RTC behind the Switch)
    s64 RTCLargestCatchUp = 0;
    u32 RTCStepsBack = 0;     // corrections back by a second (RTC ran ahead)
};

}

#endif

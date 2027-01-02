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

#ifndef SWITCH2_USBLINK_H
#define SWITCH2_USBLINK_H

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include <switch.h>

namespace Switch2
{

// The USB test link: a PC drives the app over the USB cable, for automated
// game tests (PC side: tools/switch2-link.sh). Off unless
// config.ini has debug.usb_link = 1.
//
// While it is on, the Switch is a USB device with one vendor-specific
// interface and two bulk endpoints (VID 057E, PID 3001, "melonDS NX2
// link"); Windows needs the WinUSB driver for it once (Zadig). sphaira's MTP
// is gone while melonDS runs (sphaira's process ends when it starts an NRO),
// so the link is the only USB device then.
//
// Each message, both ways: a 16-byte header (magic "NX2L", sequence number,
// text length, data length, little-endian), a line of text, the data, and
// one zero byte more when the whole is a multiple of 64 bytes long, so that
// every message ends with a short USB packet at any speed. The PC sends one
// command at a time and waits for its answer, which carries the same
// sequence number and begins with "ok" or "error".
//
// The link's thread answers the commands that need nothing of the main loop
// (files, update, ping). Input commands run on the main thread through
// Frame() and ApplyDS(); the others go to the main loop (TakeRequest, Reply).

// A command for the main loop.
struct LinkRequest
{
    u32 Seq = 0;
    std::string Line;               // the whole line
    std::vector<std::string> Words; // split at spaces; "..." keeps spaces; Words[0] is the command
    const std::string& Arg(size_t i) const; // Words[i], "" past the end
};

class UsbLink
{
public:
    UsbLink();
    ~UsbLink();

    // Starts the USB device and its thread. selfPath is the running NRO
    // (argv[0]), for update and restart.
    bool Start(const std::string& selfPath);
    // Waits a moment for an answer being sent, then stops the thread and the
    // USB device (before the program exits: the next one starts its own).
    void Stop();
    bool Running() const { return Started; }

    // Main thread, once per turn of the main loop and before
    // Input::Update: counts the turn and ends timed presses and waits.
    void Frame();
    // The Switch's buttons (HidNpadButton bits) and touch screen (in the
    // touch screen's 1280x720) that the PC holds now, for Input to add.
    u64 PadButtons() const { return PadHeld; }
    bool PanelTouch(int& x, int& y) const;
    // In a game, before Emulator::SetInput: the DS keys (active-low) and
    // the bottom screen touch (DS pixels) that the PC holds now.
    void ApplyDS(u32& keys, bool& touching, int& x, int& y) const;
    // Frames the console ran in this turn (several with fast-forward).
    void AddEmulatedFrames(int n) { EmulatedFrames += n; }
    void ResetEmulatedFrames() { EmulatedFrames = 0; }
    u64 EmulatedFrameCount() const { return EmulatedFrames; }

    // The next command for the main loop, if one waits. Each one taken
    // gets exactly one Reply ("ok ..." or "error ..."), at once or turns
    // later (a picture of the display needs the next frame drawn).
    bool TakeRequest(LinkRequest& out);
    void Reply(const LinkRequest& req, const std::string& text, std::vector<u8> data = {});

    // The PC asked the app to quit or start again (with args after the NRO's
    // path: a ROM starts at once). The main loop then ends as from the
    // library's Quit, and main() calls FinishExit() after Stop().
    bool ExitRequested() const { return ExitWanted.load(); }
    void RequestExit(bool restart, const std::string& args);
    void FinishExit();

private:
    struct Source; // data to send: a buffer or a file

    static void ThreadEntry(void* arg);
    void Run();
    Result InitUsb();
    void ExitUsb();

    bool WaitConfigured();
    // One USB transfer; false on cancel, timeout or a disconnected cable.
    bool Transfer(bool in, void* buffer, u32 size, u32& transferred, u64 timeoutNs);
    bool ReadMore();
    bool ReadBytes(void* dst, size_t size);
    bool ReadMessage(u32& seq, std::string& line, u64& dataSize);
    bool ReadData(u64 size, const std::function<void(const u8*, size_t)>& sink);
    bool EndMessage(u64 total);
    bool SendMessage(u32 seq, const std::string& text, Source& data);

    // Answers a command on this thread, or hands it to the main thread and
    // waits. dataSize bytes follow the line on the cable.
    void Handle(u32 seq, const std::string& line, u64 dataSize);
    void HandleOnMain(const LinkRequest& req, std::string& text, std::vector<u8>& data);
    bool InputCommand(const LinkRequest& req, std::string& text);

    std::string SelfPath;
    std::string SelfHash; // of the NRO file at start (hex, 12 digits)
    bool Started = false;
    bool UsbUp = false;
    Thread Worker = {};
    std::atomic<bool> Quit{false};
    UEvent Cancel = {};
    std::atomic<bool> Sending{false};

    UsbDsInterface Interface = {};
    UsbDsEndpoint EndpointIn = {}, EndpointOut = {};
    u8* RxBuffer = nullptr; // page-aligned, kTransferSize
    u8* TxBuffer = nullptr;
    u32 RxPos = 0, RxLen = 0;

    // The command for the main loop and its answer.
    Mutex Lock = {};
    CondVar Answered = {};
    bool HavePending = false; // waiting to be taken
    bool PendingTaken = false;
    bool PendingDone = false;
    LinkRequest Pending;
    std::string PendingText;
    std::vector<u8> PendingData;

    // Input the PC holds, and the timed press or wait in progress (main
    // thread only, apart from the atomics read by the getters).
    std::atomic<u64> PadHeld{0};
    std::atomic<u32> DSHeld{0};   // active-high, melonDS's order
    std::atomic<u32> DSPressed{0};
    std::atomic<bool> DSTouch{false}, PanelTouching{false};
    std::atomic<int> DSTouchX{0}, DSTouchY{0}, PanelX{0}, PanelY{0};
    enum class Timed { None, DS, Touch, Pad, Panel, Wait };
    Timed TimedKind = Timed::None;
    int TimedLeft = 0;       // turns of the main loop
    bool TimedReleased = false;
    LinkRequest TimedRequest;
    u64 Turns = 0;
    u64 EmulatedFrames = 0;

    std::atomic<bool> ExitWanted{false};
    bool ExitRestart = false;
    std::string ExitArgs;
};

}

#endif

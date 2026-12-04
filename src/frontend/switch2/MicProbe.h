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

#ifndef SWITCH2_MICPROBE_H
#define SWITCH2_MICPROBE_H

#include <atomic>
#include <string>

#include <switch.h>

namespace Switch2
{

// Step 0 of the microphone plan (docs/SWITCH2-MIC.md): measurements only,
// nothing of the emulator. With "debug.mic_probe = 1" in config.ini a
// thread looks, once per start, at what the microphone would stand on and
// logs "mic:" lines:
//  1. the audio input devices the audin service lists (ListAudioIns, and
//     the Auto and AutoFiltered lists of later firmware),
//  2. the default device: its format, and how long opening and starting
//     it take,
//  3. capture in 10 ms buffers while the screen asks for speech, blowing
//     and silence (5 s each; with "debug.mic_probe = blow": 3 s quiet, 10 s
//     of blowing without a stop, 3 s quiet, for whether the console's own
//     processing takes a long blow away): per half second the buffers,
//     their timing, and the level of each channel; the whole capture is
//     written to mic-probe.wav in the data folder, to be heard on a PC,
//  4. a second open and close, for what a game that opens the microphone
//     again would wait.
class MicProbe
{
public:
    struct Part; // what the screen asks for, and for how long

    ~MicProbe() { Stop(); }

    // mode: "blow" for the long blow, anything else for the first plan.
    bool Start(const std::string& mode);
    void Stop();

    // A note for the screen when the probe moves on (main thread only).
    bool TakeNotice(std::string& text);

private:
    static void ThreadEntry(void* arg);
    void Run();
    void ListDevices();
    void Capture();
    void Reopen();

    Thread Worker = {};
    bool Running = false;
    std::atomic<bool> Quit {false};
    std::atomic<int> Notice {0}; // 1 + a part, or one of the codes in the .cpp

    const Part* Parts = nullptr; // set before the thread starts
    int PartCount = 0;
};

}

#endif

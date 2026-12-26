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

#ifndef SWITCH2_TILT_H
#define SWITCH2_TILT_H

#include <switch.h>

namespace Switch2
{

// Which way up the Switch is held, from its motion sensors, for Settings >
// Display > Auto-rotate. The Joy-Cons' sensor while they are
// attached, otherwise the console's own (it is started only then). Main
// thread only.
class Tilt
{
public:
    // Starts or stops the sensors. The first reading after a start counts at
    // once, later ones when the console has been held so for a moment. turn:
    // what Turn() is until the way it is held shows, which it does not while
    // the console lies flat.
    void SetActive(bool on, int turn = 0);
    bool Active() const { return On; }
    // Reads the sensors: once a frame while active.
    void Update();
    // The console's sensor gets its memory back: before the program ends.
    void Shutdown();

    // View::Turn for the way it is held: 0 landscape, 3 left side up, 1
    // right side up, 2 upside down. On a TV it is 0.
    int Turn() const { return Held; }
    // Whether there has been a reading since the start.
    bool Known() const { return !First; }

    // The turn for a reading (in G; x to the console's right, y to its top,
    // z out of the screen; at rest it points down), when the picture is
    // turned by held now. Near flat or while it is shaken: held. Upside down
    // counts only with the screen upright or facing up: above someone on
    // their back the console is upside down too, with the screen facing
    // down, and the picture is to stay.
    static int Decide(float x, float y, float z, int held);

private:
    enum class Source { None, JoyCon, Console };

    bool ReadJoyCon(HidVector& a);
    bool ReadConsole(HidVector& a);
    void StartJoyCon();
    void StopConsole();

    bool On = false;
    bool First = true; // no reading yet since the start
    int Held = 0;
    int Pending = 0;   // the turn that waits until it has lasted
    u64 PendingMS = 0;
    Source From = Source::None;
    HidVector Smooth = {};

    HidSixAxisSensorHandle JoyCon = {};
    bool JoyConStarted = false;
    u64 JoyConSample = 0, JoyConSampleMS = 0;
    // The console's own sensor: set up once, then started and stopped.
    bool ConsoleReady = false, ConsoleStarted = false, ConsoleFailed = false;
};

}

#endif

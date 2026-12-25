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

#ifndef SWITCH2_MOTION_H
#define SWITCH2_MOTION_H

#include <array>

#include <switch.h>

namespace Switch2
{

// The motion sensor of what the player holds, for the Motion Pack and the
// Motion Pak in the DS's GBA slot: of the first controller when one is in use
// (a pair of Joy-Cons: the right one), otherwise of the Joy-Cons on the
// console. Main thread only.
//
// The Joy-Cons on the console have one sensor, which Tilt (Auto-rotate) uses
// as well and starts and stops by itself; hence tiltActive below.
class Motion
{
public:
    // Starts or stops the sensor. To be called again after each
    // Tilt::SetActive, which may have stopped it; tiltActive: Tilt still
    // needs it.
    void SetActive(bool on, bool tiltActive);
    bool Active() const { return On; }
    // Reads the sensor: once a frame while active.
    void Update();
    // Whether the console itself is what the player tilts.
    bool OnConsole() const { return On && Style == HidNpadStyleTag_NpadHandheld; }

    // What a DS held the same way measures, in the order and the units of
    // Platform::MotionQueryType: acceleration (m/s2; at rest it points up)
    // and rotation (rad/s) along the DS's x (right), y (to the top) and z
    // (out of the screen). turn: how far the DS's picture is turned on what
    // is held, in quarter turns clockwise (as View::Turn). A DS that lies
    // still on a table when there is no sensor.
    std::array<float, 6> Reading(int turn) const;

private:
    void Start();
    void Stop();

    bool On = false;
    bool TiltActive = false; // the sensor on the console is not ours to stop
    HidNpadIdType Id = HidNpadIdType_Handheld;
    u32 Style = 0; // the HidNpadStyleTag the handles are for, 0 for none
    HidSixAxisSensorHandle Handles[2] = {};
    int Count = 0;
    int From = -1; // the handle that sent the last sample
    u64 Sample = 0, SampleMS = 0;
    // In G (at rest it points down) and turns a second, x to the right, y to
    // the top, z out of the face.
    HidVector Accel = {0.f, 0.f, -1.f}, Gyro = {};
};

}

#endif

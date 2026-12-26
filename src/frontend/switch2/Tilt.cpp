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

#include "Tilt.h"

#include <math.h>

#include "Log.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// How long a new way up must last before the picture turns.
constexpr u64 kSettleMS = 350;
// How far a reading moves the smoothed one, per frame.
constexpr float kSmooth = 0.25f;
// A reading this far off 1 G is movement, not gravity.
constexpr float kMinG = 0.75f, kMaxG = 1.25f;
// The part of gravity along the screen below which the console lies too flat
// to tell which side is up (about 24 degrees).
constexpr float kMinAlong = 0.4f;
// The picture turns when the console is turned this far from the way up it
// shows, past the middle of 45, so that it does not go back and forth there.
constexpr float kLeaveDegrees = 60.f;
// How far out of the screen gravity may point for upside down: the screen
// faces the floor by at most about 15 degrees.
constexpr float kMaxFaceDown = 0.25f;
// The sensor is started again when it has sent nothing for this long.
constexpr u64 kQuietMS = 1000;

}

int Tilt::Decide(float x, float y, float z, int held)
{
    const float size = sqrtf(x * x + y * y + z * z);
    if (!(size >= kMinG && size <= kMaxG) || hypotf(x, y) < kMinAlong)
        return held;
    // Where gravity points: 0 to the console's bottom, 90 to its right (the
    // left side is up), -90 to its left, 180 to its top.
    const float angle = atan2f(x, -y) * (180.f / (float)M_PI);
    static const float kShown[4] = {0.f, -90.f, 180.f, 90.f};
    if (fabsf(remainderf(angle - kShown[held & 3], 360.f)) <= kLeaveDegrees)
        return held;
    const int turn = fabsf(angle) > 135.f ? 2 : angle > 45.f ? 3 : angle < -45.f ? 1 : 0;
    return turn == 2 && z > kMaxFaceDown ? held : turn;
}

void Tilt::StartJoyCon()
{
    Result rc = hidGetSixAxisSensorHandles(&JoyCon, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
    if (R_SUCCEEDED(rc))
        rc = hidStartSixAxisSensor(JoyCon);
    JoyConStarted = R_SUCCEEDED(rc);
    JoyConSampleMS = TimeMS();
    if (!JoyConStarted)
        LogPrint("tilt: the Joy-Con sensor did not start (0x%x)\n", rc);
}

void Tilt::SetActive(bool on, int turn)
{
    if (on == On)
        return;
    On = on;
    LogPrint("tilt: %s\n", on ? "on" : "off");
    if (on)
    {
        First = true;
        Held = Pending = turn & 3;
        From = Source::None;
        StartJoyCon();
        return;
    }
    if (JoyConStarted)
        hidStopSixAxisSensor(JoyCon);
    JoyConStarted = false;
    StopConsole();
}

void Tilt::StopConsole()
{
    if (ConsoleStarted)
        hidStopSevenSixAxisSensor();
    ConsoleStarted = false;
}

void Tilt::Shutdown()
{
    SetActive(false);
    if (ConsoleReady)
        hidFinalizeSevenSixAxisSensor();
    ConsoleReady = false;
}

bool Tilt::ReadJoyCon(HidVector& a)
{
    HidSixAxisSensorState state = {};
    if (JoyConStarted && hidGetSixAxisSensorStates(JoyCon, &state, 1) &&
        (state.attributes & HidSixAxisSensorAttribute_IsConnected) && state.sampling_number != JoyConSample)
    {
        JoyConSample = state.sampling_number;
        JoyConSampleMS = TimeMS();
        a = state.acceleration;
        return true;
    }
    if (TimeMS() - JoyConSampleMS < kQuietMS)
        return false;
    // Attached again after a while, or the sensor never sent anything.
    if (JoyConStarted)
        hidStopSixAxisSensor(JoyCon);
    StartJoyCon();
    return false;
}

bool Tilt::ReadConsole(HidVector& a)
{
    if (ConsoleFailed)
        return false;
    if (!ConsoleStarted)
    {
        Result rc = ConsoleReady ? 0 : hidInitializeSevenSixAxisSensor();
        ConsoleReady = R_SUCCEEDED(rc);
        if (ConsoleReady)
            rc = hidStartSevenSixAxisSensor();
        ConsoleStarted = R_SUCCEEDED(rc);
        ConsoleFailed = !ConsoleStarted;
        LogPrint("tilt: the console's own sensor: %s (0x%x)\n", ConsoleStarted ? "started" : "not available", rc);
        return false;
    }
    HidSevenSixAxisSensorState state = {};
    size_t count = 0;
    if (R_FAILED(hidGetSevenSixAxisSensorStates(&state, 1, &count)) || count == 0)
        return false;
    // libnx does not name the values: acceleration, angular velocity (three
    // each) and a quaternion, as yuzu has them. On a Switch 2 the first three
    // are the Joy-Cons' within 0.02 G.
    a = {state.unk_x18[0], state.unk_x18[1], state.unk_x18[2]};
    return true;
}

void Tilt::Update()
{
    if (!On)
        return;
    const u64 now = TimeMS();
    if (appletGetOperationMode() == AppletOperationMode_Console)
    {
        Held = Pending = 0;
        From = Source::None;
        return;
    }

    HidVector a = {};
    Source from = Source::None;
    if (hidGetNpadStyleSet(HidNpadIdType_Handheld) & HidNpadStyleTag_NpadHandheld)
    {
        StopConsole();
        if (ReadJoyCon(a))
            from = Source::JoyCon;
    }
    else if (ReadConsole(a))
        from = Source::Console;
    if (from == Source::None)
        return;

    const char* name = from == Source::JoyCon ? "Joy-Con" : "console";
    if (from != From)
    {
        // With the last reading of the other one: the same way up, the same
        // signs (the console's own sensor is not documented).
        LogPrint("tilt: the %s sensor: %.2f %.2f %.2f G, before %.2f %.2f %.2f\n", name, a.x, a.y, a.z, Smooth.x,
                 Smooth.y, Smooth.z);
        From = from;
        Smooth = a;
    }
    Smooth.x += (a.x - Smooth.x) * kSmooth;
    Smooth.y += (a.y - Smooth.y) * kSmooth;
    Smooth.z += (a.z - Smooth.z) * kSmooth;

    const int turn = Decide(Smooth.x, Smooth.y, Smooth.z, Held);
    if (turn != Pending)
    {
        Pending = turn;
        PendingMS = now;
    }
    const bool settled = First || now - PendingMS >= kSettleMS;
    First = false;
    if (turn == Held || !settled)
        return;
    Held = turn;
    LogPrint("tilt: turned %d degrees (%s sensor %.2f %.2f %.2f G)\n", turn * 90, name, Smooth.x, Smooth.y, Smooth.z);
}

}

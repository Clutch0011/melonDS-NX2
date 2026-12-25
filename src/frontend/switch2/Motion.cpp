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

#include "Motion.h"

#include <math.h>

#include "Log.h"
#include "Util.h"
#include "View.h"

namespace Switch2
{

namespace
{

// The sensor is started again when it has sent nothing for this long.
constexpr u64 kQuietMS = 500;
constexpr float kGravity = 9.80665f; // m/s2

// The controller the player holds, and its kind; 0 for none.
u32 HeldStyle(HidNpadIdType& id)
{
    const u32 first = hidGetNpadStyleSet(HidNpadIdType_No1);
    id = HidNpadIdType_No1;
    for (u32 style : {HidNpadStyleTag_NpadFullKey, HidNpadStyleTag_NpadJoyDual, HidNpadStyleTag_NpadJoyRight,
                      HidNpadStyleTag_NpadJoyLeft})
        if (first & style)
            return style;
    id = HidNpadIdType_Handheld;
    return hidGetNpadStyleSet(id) & HidNpadStyleTag_NpadHandheld;
}

const char* StyleName(u32 style)
{
    switch (style)
    {
    case HidNpadStyleTag_NpadHandheld: return "the Joy-Cons on the console";
    case HidNpadStyleTag_NpadFullKey: return "a controller";
    case HidNpadStyleTag_NpadJoyDual: return "a pair of Joy-Cons";
    case HidNpadStyleTag_NpadJoyRight: return "a right Joy-Con";
    case HidNpadStyleTag_NpadJoyLeft: return "a left Joy-Con";
    default: return "none";
    }
}

}

void Motion::Start()
{
    Count = 0;
    From = -1;
    SampleMS = TimeMS();
    if (!Style)
        return;
    const int count = Style == HidNpadStyleTag_NpadJoyDual ? 2 : 1;
    Result rc = hidGetSixAxisSensorHandles(Handles, count, Id, (HidNpadStyleTag)Style);
    for (int i = 0; i < count && R_SUCCEEDED(rc); i++)
        rc = hidStartSixAxisSensor(Handles[i]);
    if (R_SUCCEEDED(rc))
        Count = count;
    else
        LogPrint("motion: the sensor of %s did not start (0x%x)\n", StyleName(Style), rc);
}

void Motion::Stop()
{
    if (!(TiltActive && Style == HidNpadStyleTag_NpadHandheld))
        for (int i = 0; i < Count; i++)
            hidStopSixAxisSensor(Handles[i]);
    Count = 0;
    From = -1;
}

void Motion::SetActive(bool on, bool tiltActive)
{
    TiltActive = tiltActive;
    if (!on)
    {
        if (!On)
            return;
        Stop();
        Style = 0;
        On = false;
        Accel = {0.f, 0.f, -1.f};
        Gyro = {};
        LogPrint("motion: off\n");
        return;
    }
    if (!On)
    {
        On = true;
        Style = HeldStyle(Id);
        LogPrint("motion: on, %s\n", StyleName(Style));
        Start();
    }
    else if (Style == HidNpadStyleTag_NpadHandheld)
        for (int i = 0; i < Count; i++)
            hidStartSixAxisSensor(Handles[i]); // Tilt may just have stopped it
}

void Motion::Update()
{
    if (!On)
        return;
    HidNpadIdType id;
    const u32 style = HeldStyle(id);
    if (style != Style)
    {
        Stop();
        Id = id;
        Style = style;
        Accel = {0.f, 0.f, -1.f}; // not the old one's last tilt, if there is no other
        Gyro = {};
        LogPrint("motion: now %s\n", StyleName(style));
        Start();
    }
    // Of a pair the right Joy-Con counts, the left one if that is all there is.
    for (int i = Count - 1; i >= 0; i--)
    {
        HidSixAxisSensorState state = {};
        if (!hidGetSixAxisSensorStates(Handles[i], &state, 1) ||
            !(state.attributes & HidSixAxisSensorAttribute_IsConnected))
            continue;
        if (From == i && state.sampling_number == Sample)
            break; // no newer one yet
        const HidVector &a = state.acceleration, &g = state.angular_velocity;
        if (!isfinite(a.x + a.y + a.z + g.x + g.y + g.z))
            break;
        Accel = a;
        Gyro = g;
        Sample = state.sampling_number;
        SampleMS = TimeMS();
        if (From != i)
            LogPrint("motion: %s, sensor %d of %d: %.2f %.2f %.2f G\n", StyleName(Style), i + 1, Count, a.x, a.y, a.z);
        From = i;
        return;
    }
    if (Style && TimeMS() - SampleMS >= kQuietMS)
    {
        Stop();
        Start();
    }
}

std::array<float, 6> Motion::Reading(int turn) const
{
    // The Switch gives the direction gravity pulls in, the DS (as upstream's
    // Platform.h has it) the opposite; rotation has the same signs on both.
    constexpr float kTurn = 2.f * (float)M_PI;
    std::array<float, 6> out = {-Accel.x * kGravity, -Accel.y * kGravity, -Accel.z * kGravity,
                                Gyro.x * kTurn,      Gyro.y * kTurn,      Gyro.z * kTurn};
    for (int i = 0; i < 6; i += 3)
    {
        float x = out[i], down = -out[i + 1];
        View{turn}.DirectionFromSurface(x, down);
        out[i] = x;
        out[i + 1] = -down;
    }
    return out;
}

}

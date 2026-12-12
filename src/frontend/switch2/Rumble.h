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

#ifndef SWITCH2_RUMBLE_H
#define SWITCH2_RUMBLE_H

#include <switch.h>

namespace Switch2
{

// The controller's vibration, for the DS Rumble Pak: the Joy-Cons in
// handheld mode and the first controller (as Input reads them). Call Set
// every frame: it sends changes, and a vibration that goes on every few
// frames, so that it comes back after HOME. The vibration devices are
// set up again when a controller of another kind comes (as moonlight-nx2
// does). Main thread only.
class Rumble
{
public:
    // amplitude: 0 (still) to 1.
    void Set(float amplitude);
    void Stop() { Set(0.f); }

private:
    struct Target
    {
        HidNpadIdType Id;
        u32 Style = 0; // the HidNpadStyleTag the handles are for, 0 for none
        HidVibrationDeviceHandle Handles[2] = {};
        int Count = 0;
    };

    void Refresh(Target& target);
    void Send(Target& target, float amplitude);

    Target Targets[2] = {{HidNpadIdType_Handheld}, {HidNpadIdType_No1}};
    float Current = 0.f;
    int SinceSent = 0; // calls of Set since it last sent
    bool Logged = false;
};

}

#endif

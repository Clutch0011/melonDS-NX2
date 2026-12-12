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

#include "Rumble.h"

#include "Log.h"

namespace Switch2
{

namespace
{

// A motor's buzz: the low band carries it, the high band adds a little
// edge. The frequencies are those of moonlight-nx2 (Switch 2).
constexpr float kFreqLow = 160.f;
constexpr float kFreqHigh = 320.f;

// While it vibrates, the value goes out again every this many calls of Set
// (frames): the system stops the vibration on HOME and suspends us before we
// hear of it, so without this it stayed off after HOME until the game had
// stopped its motor once.
constexpr int kResendCalls = 6;

u32 VibrationStyle(HidNpadIdType id)
{
    const u32 styles = hidGetNpadStyleSet(id);
    if (styles & HidNpadStyleTag_NpadFullKey)
        return HidNpadStyleTag_NpadFullKey;
    if (styles & HidNpadStyleTag_NpadHandheld)
        return HidNpadStyleTag_NpadHandheld;
    if (styles & HidNpadStyleTag_NpadJoyDual)
        return HidNpadStyleTag_NpadJoyDual;
    if (styles & HidNpadStyleTag_NpadJoyRight)
        return HidNpadStyleTag_NpadJoyRight;
    if (styles & HidNpadStyleTag_NpadJoyLeft)
        return HidNpadStyleTag_NpadJoyLeft;
    return 0;
}

}

void Rumble::Refresh(Target& target)
{
    const u32 style = VibrationStyle(target.Id);
    if (style == target.Style)
        return;
    target.Style = style;
    target.Count = 0;
    if (!style)
        return;
    const int count = (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) ? 1 : 2;
    const Result rc = hidInitializeVibrationDevices(target.Handles, count, target.Id, (HidNpadStyleTag)style);
    if (R_SUCCEEDED(rc))
        target.Count = count;
    LogPrint("rumble: controller %d, style 0x%x: %s (0x%x)\n", (int)target.Id, style,
             R_SUCCEEDED(rc) ? "vibration ready" : "no vibration", rc);
}

void Rumble::Send(Target& target, float amplitude)
{
    if (target.Count == 0)
        return;
    const HidVibrationValue value = {
        .amp_low = amplitude,
        .freq_low = kFreqLow,
        .amp_high = amplitude * 0.5f,
        .freq_high = kFreqHigh,
    };
    const HidVibrationValue values[2] = {value, value};
    const Result rc = hidSendVibrationValues(target.Handles, values, target.Count);
    if (R_FAILED(rc) && !Logged)
    {
        Logged = true;
        LogPrint("rumble: sending to controller %d failed (0x%x)\n", (int)target.Id, rc);
    }
}

void Rumble::Set(float amplitude)
{
    const bool resend = ++SinceSent >= kResendCalls && amplitude != 0.f;
    if (amplitude == Current && !resend)
        return;
    SinceSent = 0;
    // A controller may have come or gone since the last vibration.
    if (Current == 0.f)
        for (Target& t : Targets)
            Refresh(t);
    Current = amplitude;
    for (Target& t : Targets)
        Send(t, amplitude);
}

}

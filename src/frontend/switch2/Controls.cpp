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

#include "Controls.h"

#ifdef __SWITCH__
#include <switch.h>
// Config.h keeps its own copy of the button bits.
static_assert(Switch2::Button::A == HidNpadButton_A && Switch2::Button::ZR == HidNpadButton_ZR &&
              Switch2::Button::Down == HidNpadButton_Down && Switch2::Button::StickRDown == HidNpadButton_StickRDown &&
              Switch2::Button::RightSR == HidNpadButton_RightSR && Switch2::Button::StickL == HidNpadButton_StickL,
              "Config.h's Button bits match libnx's HidNpadButton");
#endif

namespace Switch2
{

void Controls::SetBindings(const BindValues& binds, bool fastForwardToggle)
{
    Binds = binds;
    if (fastForwardToggle != FastForwardToggle)
        FastForwardOn = false;
    FastForwardToggle = fastForwardToggle;
}

void Controls::Reset()
{
    for (bool& w : WasActive)
        w = false;
    for (u8& f : InactiveFrames)
        f = 255;
    FastForwardOn = false;
    Consumed = 0;
}

void Controls::Suppress(u64 held)
{
    for (int h = 0; h < kHotkeyCount; h++)
    {
        const u64 mask = Binds[kDSKeyCount + h];
        WasActive[h] = mask && (held & mask) == mask;
        if (WasActive[h])
            InactiveFrames[h] = 0;
    }
    Consumed |= held;
}

ControlsFrame Controls::Update(u64 held)
{
    ControlsFrame out;

    u64 mask[kHotkeyCount];
    bool active[kHotkeyCount];
    for (int h = 0; h < kHotkeyCount; h++)
    {
        mask[h] = Binds[kDSKeyCount + h];
        // The Guitar Grip's buttons: any of their buttons, and only with
        // the grip in the slot.
        if (IsGuitar(h))
        {
            if (!GuitarGrip)
                mask[h] = 0;
            active[h] = (held & mask[h]) != 0;
        }
        else
            active[h] = mask[h] && (held & mask[h]) == mask[h];
    }

    // A larger active hotkey hides the ones it contains (the grip's buttons
    // are no combinations: they neither hide nor are hidden).
    bool effective[kHotkeyCount];
    for (int h = 0; h < kHotkeyCount; h++)
    {
        effective[h] = active[h];
        for (int g = 0; g < kHotkeyCount && effective[h] && !IsGuitar(h); g++)
            if (g != h && !IsGuitar(g) && active[g] && mask[g] != mask[h] && (mask[h] & mask[g]) == mask[h])
                effective[h] = false;
    }

    Consumed &= held;
    bool fired[kHotkeyCount];
    for (int h = 0; h < kHotkeyCount; h++)
    {
        fired[h] = effective[h] && !WasActive[h] && InactiveFrames[h] >= kRefireFrames;
        WasActive[h] = active[h];
        if (active[h])
            InactiveFrames[h] = 0;
        else if (InactiveFrames[h] < 255)
            InactiveFrames[h]++;
    }

    const bool ffHold = !FastForwardToggle;
    u64 withheld = 0;
    for (int h = 0; h < kHotkeyCount; h++)
    {
        const Bind b = (Bind)(kDSKeyCount + h);
        // Hotkeys that last while held keep their buttons while effective;
        // the ones that fire once keep them until they are released.
        // Buttons still held from a hotkey that fired (or from the menu)
        // start no lasting one: after ZL + ZR, letting go of ZL first does
        // not fast-forward on ZR.
        const bool guitar = IsGuitar(h);
        const bool continuous = guitar || b == Bind::Mic || b == Bind::PointerTouch || (b == Bind::FastForward && ffHold);
        // A grip button counts the buttons held, not all of its own.
        const u64 own = guitar ? (held & mask[h]) : mask[h];
        if (continuous && (own & Consumed))
            effective[h] = false;
        if (continuous ? effective[h] : fired[h])
        {
            if (continuous)
                withheld |= own;
            else
                Consumed |= own;
        }
        if (guitar && effective[h])
            out.GuitarKeys |= 1u << ((int)b - (int)Bind::GuitarGreen);
    }
    withheld |= Consumed;

    out.Menu = fired[Hotkey(Bind::Menu)];
    out.QuickSave = fired[Hotkey(Bind::QuickSave)];
    out.QuickLoad = fired[Hotkey(Bind::QuickLoad)];
    out.SwapScreens = fired[Hotkey(Bind::SwapScreens)];
    out.SunUp = fired[Hotkey(Bind::SunUp)];
    out.SunDown = fired[Hotkey(Bind::SunDown)];
    out.Mic = effective[Hotkey(Bind::Mic)];
    out.PointerTouch = effective[Hotkey(Bind::PointerTouch)];
    if (ffHold)
        out.FastForward = effective[Hotkey(Bind::FastForward)];
    else
    {
        if (fired[Hotkey(Bind::FastForward)])
            FastForwardOn = !FastForwardOn;
        out.FastForward = FastForwardOn;
    }

    const u64 free = held & ~withheld;
    u32 keys = 0xFFF;
    for (int k = 0; k < kDSKeyCount; k++)
        if (free & Binds[k])
            keys &= ~(1u << k);
    out.DSKeys = keys;
    return out;
}

}

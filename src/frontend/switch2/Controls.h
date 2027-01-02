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

#ifndef SWITCH2_CONTROLS_H
#define SWITCH2_CONTROLS_H

#include <switch/types.h>

#include "Config.h"

namespace Switch2
{

// What the buttons held in one frame do during a game.
struct ControlsFrame
{
    u32 DSKeys = 0xFFF; // active-low, in melonDS's order (bit 0 = A ... bit 11 = Y)
    // Hotkeys that fired this frame (once per press).
    bool Menu = false;
    bool QuickSave = false;
    bool QuickLoad = false;
    bool SunUp = false;   // the solar sensor's light, a step up or down
    bool SunDown = false;
    // States.
    bool FastForward = false; // while held, or toggled on
    bool Mic = false;         // while held
    bool PointerTouch = false; // while held (TouchPointer)
    u32 GuitarKeys = 0;       // the Guitar Grip's buttons held: bit 0 green ... 3 blue
};

// Turns the buttons into DS keys and hotkeys (Config's Bind values).
//
// A hotkey is active while all its buttons are held. When the buttons of
// two active hotkeys overlap and one has all the other's buttons and more
// (ZL + ZR against ZR), only the larger one counts. A hotkey fires on the
// frame it becomes active, never again while held, and not again until it
// was let go for kRefireFrames: a button read as released for a frame or
// two (a quick double press, or the switch bouncing) fired a quick save
// twice 39 ms apart (Log 21). Its buttons then do not
// reach the DS until each is released, so that ZL + L saves without the
// game seeing L; the DS keys keep working meanwhile.
class Controls
{
public:
    Controls() { Reset(); }

    // binds: as WithPointer (Config.h) gives them.
    void SetBindings(const BindValues& binds, bool fastForwardToggle);
    // With the Guitar Grip in the GBA slot, its buttons work (each while any
    // of its Switch buttons is held, as a DS key) and those buttons then do
    // nothing else; without it they are not bound.
    void SetGuitarGrip(bool inserted) { GuitarGrip = inserted; }

    // At the start of a game: forgets held hotkeys and fast-forward.
    void Reset();

    // After the game waited (the in-game menu): the buttons held now reach
    // the DS only once released, and hotkeys they complete do not fire,
    // so that the button that closed the menu does nothing in the game.
    void Suppress(u64 held);

    // Fast-forward was refused: in toggle mode it is off again, and does not
    // come back by itself when the reason has gone.
    void StopFastForward() { FastForwardOn = false; }

    ControlsFrame Update(u64 held);

private:
    static constexpr int kRefireFrames = 6; // 0.1 s
    static int Hotkey(Bind b) { return (int)b - kDSKeyCount; }
    static bool IsGuitar(int hotkey)
    {
        const Bind b = (Bind)(kDSKeyCount + hotkey);
        return b >= Bind::GuitarGreen && b <= Bind::GuitarBlue;
    }

    BindValues Binds {};
    bool FastForwardToggle = false;
    bool GuitarGrip = false;
    bool WasActive[kHotkeyCount] = {};
    // Frames since each hotkey was last active (saturating).
    u8 InactiveFrames[kHotkeyCount];
    bool FastForwardOn = false; // toggle mode
    u64 Consumed = 0;           // buttons of fired hotkeys, until released
};

}

#endif

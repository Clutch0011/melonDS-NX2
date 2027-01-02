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
#ifndef SWITCH2_WIRELESSPACE_H
#define SWITCH2_WIRELESSPACE_H

#include <algorithm>

#include "WMService.h"
#include "types.h"

namespace Switch2
{

// In a fast room, how long a frame may wait for the other players without
// coming late to the screen: what a refresh leaves beside the work that comes
// after such a wait. How much that is differs from game to game (some start
// their rounds before most of a frame's work), so it is measured: from the end
// of a frame's last wait until the frame is on its way.
class WirelessPace
{
public:
    using u64 = melonDS::u64;

    explicit WirelessPace(u64 refreshUS) : RefreshUS(refreshUS) {}

    // Before a frame. sinceUS: since the frame before was on its way.
    u64 Room(u64 sinceUS)
    {
        WaitedBefore = melonDS::WMService::ThreadWaitTimeUS();
        const u64 taken = sinceUS + AfterUS + kMarginUS;
        return taken < RefreshUS ? RefreshUS - taken : 0;
    }

    // The frame is on its way; it took this long, all in all.
    void Frame(u64 tookUS)
    {
        const u64 waited = melonDS::WMService::ThreadWaitTimeUS() - WaitedBefore;
        WorkUS = (WorkUS * 15 + (tookUS > waited ? tookUS - waited : 0)) / 16;
        // Quickly up and slowly down: nearly all frames should be in time, not
        // the average one. Without a wait there is nothing to measure; it then
        // goes down as well, or one long frame could end the waiting for good.
        const u64 after = waited ? std::min(melonDS::WMService::ThreadSinceWaitUS(), RefreshUS) : WorkUS / 2;
        if (after > AfterUS)
            AfterUS += waited ? (after - AfterUS) / 4 : 0;
        else
            AfterUS -= (AfterUS - after) / 64;
    }

    u64 After() const { return AfterUS; }

private:
    static constexpr u64 kMarginUS = 1500; // the GPU's work, and what varies
    const u64 RefreshUS;
    u64 WorkUS = 8000, AfterUS = 6000, WaitedBefore = 0;
};

}

#endif

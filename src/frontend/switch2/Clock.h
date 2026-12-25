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

#ifndef SWITCH2_CLOCK_H
#define SWITCH2_CLOCK_H

#include <switch.h>

namespace Switch2
{

// One clock of the clock service (clkrst) that the emulator can raise to its
// highest rate while a game runs: the CPU, as SW2PS2 and OunceSX2 set it (its
// highest rate without the system's boost mode, which would drop the GPU
// clock), and the GPU, for the OpenGL renderer.
//
// It starts at the system's rate; SetMax() switches. SetMax(false) and Close()
// put back the system's rate, so the next program hbloader starts gets the
// normal clock: the one before SetMax(true), or the one the system set
// meanwhile (it has other rates in the dock).
class BoostClock
{
public:
    // Opens the clock's session and logs its rate and the rates it allows.
    // The clock service must be open (Clocks::Init).
    bool Open(PcvModuleId module, const char* name);
    void Close();

    bool Available() const { return Ready; }
    bool IsMax() const { return WantMax; }
    u32 MaxMHz() const { return MaxHz / 1000000; }

    // Sets the clock to its highest rate, or back to the rate before.
    bool SetMax(bool on);

    // Once a second: reads the rate (MHz, 0 if unknown). If the system
    // changed it while the maximum is on (a mode change, for one), logs that
    // and sets the maximum again.
    u32 Check();

private:
    u32 ReadHz();

    const char* Name = "";
    bool Ready = false;
    ClkrstSession Session = {};
    u32 MaxHz = 0;
    u32 PrevHz = 0; // the system's rate, to go back to
    u32 LastHz = 0; // the rate Check() saw last
    bool WantMax = false;
};

// The clock service, with the CPU and GPU clocks; the memory clock is only
// logged.
class Clocks
{
public:
    // Opens the clock service and the clocks. False if the service is not
    // available (the clocks then stay as the system sets them).
    bool Init();
    // Puts the clocks back (see BoostClock::Close) and closes the service.
    void Shutdown();

    BoostClock Cpu;
    BoostClock Gpu;

private:
    bool ServiceOpen = false;
};

}

#endif

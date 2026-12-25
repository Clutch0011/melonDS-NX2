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

#include "Clock.h"

#include <algorithm>
#include <stdio.h>

#include "Log.h"

namespace Switch2
{

namespace
{

constexpr int kMaxRates = 32;

// A rate within this of the target counts as the target (the service may
// round what it is given).
constexpr u32 kToleranceHz = 1'000'000;

struct Rates
{
    u32 Hz[kMaxRates] = {};
    s32 Count = 0;
    PcvClockRatesListType Type = PcvClockRatesListType_Invalid;
    Result Rc = 0;

    // The highest rate: the upper bound of a range, else the largest listed.
    u32 Max() const
    {
        if (R_FAILED(Rc) || Count <= 0)
            return 0;
        if (Type == PcvClockRatesListType_Range && Count >= 2)
            return Hz[1];
        u32 m = 0;
        for (int i = 0; i < Count && i < kMaxRates; i++)
            m = std::max(m, Hz[i]);
        return m;
    }

    // " 1020 1224 ..." in MHz.
    void Format(char* out, size_t size) const
    {
        out[0] = 0;
        size_t pos = 0;
        for (int i = 0; i < Count && i < kMaxRates && pos < size; i++)
            pos += snprintf(out + pos, size - pos, " %u", Hz[i] / 1000000);
    }
};

Rates PossibleRates(ClkrstSession* session)
{
    Rates r;
    r.Rc = clkrstGetPossibleClockRates(session, r.Hz, kMaxRates, &r.Type, &r.Count);
    return r;
}

const char* RatesTypeName(PcvClockRatesListType type)
{
    switch (type)
    {
    case PcvClockRatesListType_Discrete: return "list";
    case PcvClockRatesListType_Range: return "range";
    default: return "?";
    }
}

// Logs the current and possible rates of a clock the emulator does not change.
void LogOtherClock(const char* name, PcvModuleId module)
{
    ClkrstSession session;
    if (R_FAILED(clkrstOpenSession(&session, module, 3)))
    {
        LogPrint("clock: %s: no session\n", name);
        return;
    }
    u32 hz = 0;
    clkrstGetClockRate(&session, &hz);
    const Rates rates = PossibleRates(&session);
    char list[256];
    rates.Format(list, sizeof(list));
    LogPrint("clock: %s %u MHz; possible (%s):%s\n", name, hz / 1000000, RatesTypeName(rates.Type), list);
    clkrstCloseSession(&session);
}

}

bool BoostClock::Open(PcvModuleId module, const char* name)
{
    Name = name;
    const Result rc = clkrstOpenSession(&Session, module, 3);
    if (R_FAILED(rc))
    {
        LogPrint("clock: no %s clock session (0x%x)\n", name, rc);
        return false;
    }

    LastHz = ReadHz();
    const Rates rates = PossibleRates(&Session);
    MaxHz = rates.Max();
    char list[256];
    rates.Format(list, sizeof(list));
    LogPrint("clock: %s %u MHz, max %u MHz; possible (%s, rc 0x%x):%s\n",
             name, LastHz / 1000000, MaxHz / 1000000, RatesTypeName(rates.Type), rates.Rc, list);
    Ready = true;
    return true;
}

void BoostClock::Close()
{
    if (!Ready)
        return;
    SetMax(false);
    clkrstCloseSession(&Session);
    Ready = false;
}

u32 BoostClock::ReadHz()
{
    u32 hz = 0;
    if (R_FAILED(clkrstGetClockRate(&Session, &hz)))
        return 0;
    return hz;
}

bool BoostClock::SetMax(bool on)
{
    if (!Ready || on == WantMax)
        return Ready;

    const u32 before = ReadHz();
    Result rc;
    if (on)
    {
        if (!MaxHz)
        {
            LogPrint("clock: the %s's highest rate is not known; not changed\n", Name);
            return false;
        }
        PrevHz = before;
        rc = clkrstSetClockRate(&Session, MaxHz);
    }
    else
    {
        // Not the rate seen last: the system has set its own since the last
        // Check() (docked or undocked, for one), and that one stays.
        const bool bySystem = before && before != LastHz;
        rc = PrevHz && !bySystem ? clkrstSetClockRate(&Session, PrevHz) : 0;
    }
    const u32 after = ReadHz();
    LogPrint("clock: %s %u -> %u MHz (%s, rc 0x%x)\n",
             Name, before / 1000000, after / 1000000, on ? "max" : "back to the rate before", rc);

    if (R_FAILED(rc))
        return false;
    WantMax = on;
    LastHz = after;
    return true;
}

u32 BoostClock::Check()
{
    if (!Ready)
        return 0;

    u32 hz = ReadHz();
    if (WantMax && hz && hz + kToleranceHz < MaxHz)
    {
        if (hz != LastHz)
            PrevHz = hz; // that of the dock or of handheld mode, as it is now
        const Result rc = clkrstSetClockRate(&Session, MaxHz);
        const u32 after = ReadHz();
        LogPrint("clock: the system set the %s to %u MHz; set to max again: %u MHz (rc 0x%x)\n",
                 Name, hz / 1000000, after / 1000000, rc);
        hz = after;
    }
    else if (!WantMax && hz != LastHz)
    {
        LogPrint("clock: the system changed the %s clock: %u -> %u MHz\n", Name, LastHz / 1000000, hz / 1000000);
    }
    LastHz = hz;
    return hz / 1000000;
}

bool Clocks::Init()
{
    const Result rc = clkrstInitialize();
    if (R_FAILED(rc))
    {
        LogPrint("clock: clkrst unavailable (0x%x); the clocks stay as the system sets them\n", rc);
        return false;
    }
    ServiceOpen = true;
    Cpu.Open(PcvModuleId_CpuBus, "CPU");
    Gpu.Open(PcvModuleId_GPU, "GPU");
    LogOtherClock("memory", PcvModuleId_EMC);
    return true;
}

void Clocks::Shutdown()
{
    Cpu.Close();
    Gpu.Close();
    if (ServiceOpen)
        clkrstExit();
    ServiceOpen = false;
}

}

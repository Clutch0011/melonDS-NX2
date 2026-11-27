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

#ifndef SWITCH2_POWER_H
#define SWITCH2_POWER_H

#include <switch.h>

namespace Switch2
{

// The power supply, the battery and the speed the CPU really runs at.
//
// On battery with the GPU clock at its maximum (1389 MHz), the system runs
// the CPU and the GPU at half speed, while clkrst still reads the clocks it
// set (SWITCH2.md Logs 38-42; the CPU maximum on battery and any connected
// charger do not cause it). main.cpp therefore keeps the GPU at its maximum
// only while a charger is connected (OnBattery, TakeBatteryChange).
//
// The CPU speed comes from a chain of dependent adds (one cycle each) timed
// with the system counter, which runs at a fixed rate whatever the CPU clock
// (31.25 MHz on the Switch 2; armGetSystemTickFreq), so that a slowdown
// clkrst does not show still appears in the log.
struct PowerSample
{
    int Charger = -1;          // PsmChargerType, -1 if unknown
    int EnoughPower = -1;      // psmIsEnoughPowerSupplied: 1, 0, -1 if unknown
    int VoltageState = -1;     // PsmBatteryVoltageState, -1 if unknown
    int BatteryPercent = -1;
    double RawPercent = -1;
    bool HaveFields = false;   // psmGetBatteryChargeInfoFields
    PsmBatteryChargeInfoFields Fields = {};
    float SkinC = -1000;       // tc skin temperature, -1000 if unknown
    int ApmConfig = -1;        // the performance configuration of the current performance mode
    u32 CpuProbeMHz = 0;       // 0 if not measured
    double QueryMS = 0;        // how long the service queries took
};

class PowerMonitor
{
public:
    // Opens psm, tc and apm (whichever it can) and logs the start state.
    // (The SoC and board temperatures of ts are left out: reading both
    // takes 3-4 ms, Log 42.)
    void Init();
    void Shutdown();

    // Every frame: logs the state at once when the system signals a change
    // of the charger, the power supply or the battery voltage state. Cheap
    // (a wait with no timeout on the psm event).
    void Poll();

    // Once a second in game: logs the `power:` line (charger, battery level,
    // skin temperature, the CPU's real speed; about 0.1 ms). cpuMHz is the
    // CPU clock clkrst reports.
    void Report(u32 cpuMHz);

    // Whether the console runs on its battery (no charger); false if unknown.
    bool OnBattery() const { return LastCharger == PsmChargerType_Unconnected; }
    // True once after OnBattery() changed (seen by Poll or Report).
    bool TakeBatteryChange()
    {
        const bool changed = OnBattery() != ReportedBattery;
        ReportedBattery = OnBattery();
        return changed;
    }

    // A short summary for the overlay ("battery 69%  real cpu 1100 / 1100  skin 40.1 C").
    const char* OverlayText() const { return Overlay; }

    // The CPU's real speed now, in MHz (the best of a few short runs).
    static u32 ProbeCpuMHz();

private:
    // full: also the power supply, the battery voltage, the charge info and
    // the performance configuration (for the state lines).
    PowerSample Sample(bool full);
    void LogChange(const PowerSample& s, const char* why);

    bool PsmOpen = false, TcOpen = false, ApmOpen = false;
    bool HaveSession = false;
    PsmSession Session = {};

    int LastCharger = -2;
    bool ReportedBattery = false;
    char Overlay[96] = "";
};

}

#endif

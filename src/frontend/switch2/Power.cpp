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

#include "Power.h"

#include <algorithm>
#include <stdint.h>
#include <stdio.h>

#include "Log.h"

namespace Switch2
{

namespace
{

// The CPU probe: kProbeLoops x 64 dependent adds (32768 cycles: 30 us at
// 1100 MHz, 0.1% per counter tick at 31.25 MHz), the best of kProbeRuns so
// that a run the thread was preempted in does not count.
constexpr u64 kProbeLoops = 512;
constexpr u64 kAddsPerLoop = 64;
constexpr int kProbeRuns = 3;

// The system counter, after the instructions before it have finished.
inline u64 CounterNow()
{
    u64 t;
    asm volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(t) : : "memory");
    return t;
}

__attribute__((noinline)) u64 AddChainTicks()
{
    u64 x = 0, n = kProbeLoops;
    const u64 t0 = CounterNow();
    // Each add needs the one before it: one add per cycle, whatever the
    // core could otherwise run in parallel. The loop counter runs beside it.
    asm volatile(
        "1:\n\t"
        ".rept 64\n\t"
        "add %0, %0, #1\n\t"
        ".endr\n\t"
        "subs %1, %1, #1\n\t"
        "b.ne 1b\n\t"
        : "+r"(x), "+r"(n)
        :
        : "cc");
    const u64 t1 = CounterNow();
    return t1 - t0;
}

const char* ChargerName(int c)
{
    switch (c)
    {
    case PsmChargerType_Unconnected: return "none";
    case PsmChargerType_EnoughPower: return "enough power";
    case PsmChargerType_LowPower: return "low power";
    case PsmChargerType_NotSupported: return "not supported";
    case -1: return "unknown";
    default: return "other";
    }
}

const char* VoltageName(int v)
{
    switch (v)
    {
    case PsmBatteryVoltageState_NeedsShutdown: return "needs shutdown";
    case PsmBatteryVoltageState_NeedsSleep: return "needs sleep";
    case PsmBatteryVoltageState_NoPerformanceBoost: return "no performance boost";
    case PsmBatteryVoltageState_Normal: return "normal";
    case -1: return "unknown";
    default: return "other";
    }
}

const char* YesNo(int v)
{
    return v < 0 ? "unknown" : v ? "yes" : "no";
}

// "52.3 C" or "-".
void FormatC(char* out, size_t size, float c)
{
    if (c <= -1000)
        snprintf(out, size, "-");
    else
        snprintf(out, size, "%.1f C", c);
}

}

u32 PowerMonitor::ProbeCpuMHz()
{
    u64 best = UINT64_MAX;
    for (int i = 0; i < kProbeRuns; i++)
        best = std::min(best, AddChainTicks());
    if (!best || best == UINT64_MAX)
        return 0;
    const double cycles = (double)(kProbeLoops * kAddsPerLoop);
    const double seconds = (double)best / armGetSystemTickFreq();
    return (u32)(cycles / seconds / 1e6 + 0.5);
}

void PowerMonitor::Init()
{
    const Result psmRc = psmInitialize();
    PsmOpen = R_SUCCEEDED(psmRc);
    Result sessionRc = 0;
    if (PsmOpen)
    {
        sessionRc = psmBindStateChangeEvent(&Session, true, true, true);
        HaveSession = R_SUCCEEDED(sessionRc);
    }
    const Result tcRc = tcInitialize();
    TcOpen = R_SUCCEEDED(tcRc);
    const Result apmRc = apmInitialize();
    ApmOpen = R_SUCCEEDED(apmRc);

    LogPrint("power: services | psm rc 0x%x, state change events rc 0x%x | tc rc 0x%x | apm rc 0x%x"
             " | cpu probe: %llu dependent adds, best of %d, counter %llu Hz\n",
             psmRc, sessionRc, tcRc, apmRc, (unsigned long long)(kProbeLoops * kAddsPerLoop), kProbeRuns,
             (unsigned long long)armGetSystemTickFreq());

    LogChange(Sample(true), "at startup");
    ReportedBattery = OnBattery();
}

void PowerMonitor::Shutdown()
{
    if (HaveSession)
        psmUnbindStateChangeEvent(&Session);
    HaveSession = false;
    if (ApmOpen)
        apmExit();
    if (TcOpen)
        tcExit();
    if (PsmOpen)
        psmExit();
    ApmOpen = TcOpen = PsmOpen = false;
}

PowerSample PowerMonitor::Sample(bool full)
{
    PowerSample s;
    const u64 start = armGetSystemTick();
    if (PsmOpen)
    {
        PsmChargerType charger;
        if (R_SUCCEEDED(psmGetChargerType(&charger)))
            s.Charger = (int)charger;
        u32 percent = 0;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&percent)))
            s.BatteryPercent = (int)percent;
    }
    s32 milli = 0;
    if (TcOpen && R_SUCCEEDED(tcGetSkinTemperatureMilliC(&milli)))
        s.SkinC = milli / 1000.f;

    if (full && PsmOpen)
    {
        bool enough = false;
        if (R_SUCCEEDED(psmIsEnoughPowerSupplied(&enough)))
            s.EnoughPower = enough ? 1 : 0;
        PsmBatteryVoltageState voltage;
        if (R_SUCCEEDED(psmGetBatteryVoltageState(&voltage)))
            s.VoltageState = (int)voltage;
        double raw = 0;
        if (R_SUCCEEDED(psmGetRawBatteryChargePercentage(&raw)))
            s.RawPercent = raw;
        s.HaveFields = R_SUCCEEDED(psmGetBatteryChargeInfoFields(&s.Fields));
    }
    if (full && ApmOpen)
    {
        u32 config = 0;
        if (R_SUCCEEDED(apmGetPerformanceConfiguration(appletGetPerformanceMode(), &config)))
            s.ApmConfig = (int)config;
    }
    s.QueryMS = armTicksToNs(armGetSystemTick() - start) / 1e6;

    s.CpuProbeMHz = ProbeCpuMHz();
    return s;
}

// The full state, including the charger's limits, when something changed.
void PowerMonitor::LogChange(const PowerSample& s, const char* why)
{
    char skin[16];
    FormatC(skin, sizeof(skin), s.SkinC);
    LogPrint("power: state %s | charger %s, enough power %s, battery voltage %s, battery %d%% (raw %.2f)"
             " | skin %s | apm config 0x%08x | cpu probe %u MHz | queried in %.2f ms\n",
             why, ChargerName(s.Charger), YesNo(s.EnoughPower), VoltageName(s.VoltageState), s.BatteryPercent,
             s.RawPercent, skin, (u32)s.ApmConfig, s.CpuProbeMHz, s.QueryMS);
    if (s.HaveFields)
    {
        const PsmBatteryChargeInfoFields& f = s.Fields;
        LogPrint("power: charge info | battery %u mV, %.1f C, charging %s, fast charging %s, age %.1f%%"
                 " | input limit %u mA, fast charge limit %u mA, charge voltage limit %u mV, boost limit %u mA"
                 " | charger type %d, input %u mV %u mA, usb charger type %u, power role %u, vdd50 %d, hi-z %u\n",
                 f.battery_charge_milli_voltage, f.temperature_celcius / 1000.0, f.battery_charging ? "yes" : "no",
                 f.fast_battery_charging ? "yes" : "no", f.battery_age_percentage / 1000.0,
                 f.input_current_limit, f.fast_charge_current_limit, f.charge_voltage_limit,
                 f.boost_mode_current_limit, (int)f.charger_type, f.charger_input_voltage_limit,
                 f.charger_input_current_limit, f.usb_charger_type, f.usb_power_role, (int)f.vdd50_state,
                 f.hi_z_mode);
    }
    LastCharger = s.Charger;
}

void PowerMonitor::Poll()
{
    if (!HaveSession)
        return;
    if (R_FAILED(eventWait(&Session.StateChangeEvent, 0)))
        return;
    eventClear(&Session.StateChangeEvent);
    LogChange(Sample(true), "changed (system event)");
}

void PowerMonitor::Report(u32 cpuMHz)
{
    const u64 start = armGetSystemTick();
    const PowerSample s = Sample(false);
    const double sampledMS = armTicksToNs(armGetSystemTick() - start) / 1e6;

    // The psm event covers the changes; this catches a missed one.
    if (s.Charger != LastCharger)
        LogChange(Sample(true), "changed (once-a-second check)");

    char skin[16];
    FormatC(skin, sizeof(skin), s.SkinC);
    LogPrint("power: charger %s, battery %d%%, skin %s | cpu probe %u MHz (clkrst %u) | sampled in %.2f ms\n",
             ChargerName(s.Charger), s.BatteryPercent, skin, s.CpuProbeMHz, cpuMHz, sampledMS);

    const char* plug = s.Charger < 0 ? "?" : s.Charger == PsmChargerType_Unconnected ? "battery" : "plugged";
    snprintf(Overlay, sizeof(Overlay), "%s %d%%  real cpu %u / %u  skin %s",
             plug, s.BatteryPercent, s.CpuProbeMHz, cpuMHz, skin);
}

}

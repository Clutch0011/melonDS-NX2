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

#include "Util.h"

#include "Lang.h"

#include <atomic>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

#include <switch.h>

namespace Switch2
{

static u64 StartTick = 0;
static u64 CoreMask = 0;
static int MainCore = -1;
static u64 WorkerCoreMask = 0;
static std::atomic<unsigned> NextCoreIndex {0};

static thread_local bool OnMainThread = false;
static u64 MainWaitTicks = 0; // main thread only
static u64 MainWaitCount = 0; // main thread only
static std::vector<ThreadInfo> Threads; // main thread only

void UtilInit()
{
    StartTick = armGetSystemTick();
    OnMainThread = true;

    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
        mask = 0;
    CoreMask = mask;
    MainCore = svcGetCurrentProcessorNumber();

    // Keep the main (emulation) thread's core to itself.
    WorkerCoreMask = mask & ~(1ULL << MainCore);
}

u64 ProcessCoreMask()
{
    return CoreMask;
}

int MainThreadCore()
{
    return MainCore;
}

bool IsMainThread()
{
    return OnMainThread;
}

void AddMainThreadWait(u64 ticks)
{
    MainWaitTicks += ticks;
    MainWaitCount++;
}

u64 MainThreadWaitTicks()
{
    return MainWaitTicks;
}

u64 MainThreadWaitCount()
{
    return MainWaitCount;
}

void RegisterThread(const char* name, Handle handle, int core)
{
    Threads.push_back({name, handle, core, 0, false});
}

void UnregisterThread(Handle handle)
{
    for (auto it = Threads.begin(); it != Threads.end(); ++it)
    {
        if (it->ThreadHandle == handle)
        {
            Threads.erase(it);
            return;
        }
    }
}

std::vector<ThreadInfo>& RegisteredThreads()
{
    return Threads;
}

std::string DataPath(const std::string& name)
{
    return std::string(kDataDir) + "/" + name;
}

bool FileExists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool DirExists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool MakeDirs(const std::string& path)
{
    if (DirExists(path))
        return true;

    // Create each parent after the device prefix ("sdmc:/").
    size_t start = path.find(":/");
    start = (start == std::string::npos) ? 1 : start + 2;

    for (size_t pos = path.find('/', start); pos != std::string::npos; pos = path.find('/', pos + 1))
        mkdir(path.substr(0, pos).c_str(), 0777);

    mkdir(path.c_str(), 0777);
    return DirExists(path);
}

u64 TimeUS()
{
    return armTicksToNs(armGetSystemTick() - StartTick) / 1000;
}

std::string FileNameOf(const std::string& path)
{
    size_t slash = path.find_last_of('/');
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

std::string PathForROM(const std::string& romPath, const char* extension)
{
    size_t slash = romPath.find_last_of('/');
    size_t dot = romPath.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        return romPath + extension;
    return romPath.substr(0, dot) + extension;
}

std::string SavePathForROM(const std::string& romPath)
{
    return PathForROM(romPath, ".sav");
}

u64 UTCNow()
{
    u64 utc = 0;
    if (R_FAILED(timeGetCurrentTime(TimeType_Default, &utc)))
        return 0;
    return utc;
}

std::string FormatWhen(u64 utc)
{
    if (utc == 0)
        return "";

    TimeCalendarTime when = {}, now = {};
    TimeCalendarAdditionalInfo whenInfo = {}, nowInfo = {};
    if (R_FAILED(timeToCalendarTimeWithMyRule(utc, &when, &whenInfo)) ||
        R_FAILED(timeToCalendarTimeWithMyRule(UTCNow(), &now, &nowInfo)))
        return "";

    char out[48];
    const bool sameYear = when.year == now.year;
    if (UiLanguage() == Language::Korean)
    {
        // \uC624\uB298 (today), \uC5B4\uC81C (yesterday), \uC6D4 (month), \uC77C (day), \uB144 (year).
        if (sameYear && whenInfo.yday == nowInfo.yday)
            snprintf(out, sizeof(out), "\xEC\x98\xA4\xEB\x8A\x98 %02d:%02d", when.hour, when.minute);
        else if (sameYear && whenInfo.yday + 1 == nowInfo.yday)
            snprintf(out, sizeof(out), "\xEC\x96\xB4\xEC\xA0\x9C %02d:%02d", when.hour, when.minute);
        else if (sameYear)
            snprintf(out, sizeof(out), "%d\xEC\x9B\x94 %d\xEC\x9D\xBC %02d:%02d", when.month, when.day, when.hour,
                     when.minute);
        else
            snprintf(out, sizeof(out), "%d\xEB\x85\x84 %d\xEC\x9B\x94 %d\xEC\x9D\xBC", when.year, when.month, when.day);
        return out;
    }

    static const char* kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                      "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (sameYear && whenInfo.yday == nowInfo.yday)
        snprintf(out, sizeof(out), "Today %02d:%02d", when.hour, when.minute);
    else if (sameYear && whenInfo.yday + 1 == nowInfo.yday)
        snprintf(out, sizeof(out), "Yesterday %02d:%02d", when.hour, when.minute);
    else if (sameYear)
        snprintf(out, sizeof(out), "%s %d %02d:%02d", kMonths[(when.month + 11) % 12], when.day, when.hour, when.minute);
    else
        snprintf(out, sizeof(out), "%s %d %d", kMonths[(when.month + 11) % 12], when.day, when.year);
    return out;
}

u64 TimeMS()
{
    return TimeUS() / 1000;
}

int NextWorkerCore()
{
    if (WorkerCoreMask == 0)
        return -2;

    int cores[64];
    int count = 0;
    for (int i = 0; i < 64; i++)
    {
        if (WorkerCoreMask & (1ULL << i))
            cores[count++] = i;
    }

    return cores[NextCoreIndex++ % count];
}

int BackgroundCore()
{
    if (WorkerCoreMask == 0)
        return -2;

    for (int i = 0; i < 64; i++)
    {
        if (WorkerCoreMask & (1ULL << i))
            return i;
    }
    return -2;
}

}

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

#include "Archive.h"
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

bool KeepPreviousFile(const std::string& name, const std::string& previous)
{
    const std::string from = DataPath(name);
    const std::string to = DataPath(previous);
    if (!FileExists(from))
        return false;
    remove(to.c_str());
    return rename(from.c_str(), to.c_str()) == 0;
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
    // '|' only ever ends a zip's path (FAT names cannot hold it).
    size_t cut = path.find_last_of("/|");
    return (cut == std::string::npos) ? path : path.substr(cut + 1);
}

std::string FolderOfROM(const std::string& romPath)
{
    const std::string file = romPath.substr(0, romPath.find(Archive::kSeparator));
    const size_t slash = file.find_last_of('/');
    return slash == std::string::npos ? std::string() : file.substr(0, slash);
}

std::string PathForROM(const std::string& romPath, const char* extension)
{
    std::string base = romPath;
    if (Archive::IsMember(romPath))
    {
        const std::string folder = FolderOfROM(romPath);
        base = (folder.empty() ? "" : folder + "/") + FileNameOf(romPath);
    }
    size_t slash = base.find_last_of('/');
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        return base + extension;
    return base.substr(0, dot) + extension;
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

static std::string FormatMoment(u64 utc, bool dayOnly)
{
    if (utc == 0)
        return "";

    TimeCalendarTime when = {}, now = {};
    TimeCalendarAdditionalInfo whenInfo = {}, nowInfo = {};
    if (R_FAILED(timeToCalendarTimeWithMyRule(utc, &when, &whenInfo)) ||
        R_FAILED(timeToCalendarTimeWithMyRule(UTCNow(), &now, &nowInfo)))
        return "";

    // Today and yesterday by name with the time, other days of this year
    // with the time, older ones with the year: in each language's order.
    struct DateStyle
    {
        const char* Today;
        const char* Yesterday;
        const char* Months[12]; // none: the month as a number (CJK)
        enum { MonthDay, DayMonth, DayDotMonth, Cjk } Order;
        const char *MonthMark, *DayMark, *YearMark; // Cjk: after each number
    };
    static const DateStyle kStyles[] = {
        // English: Jan 5 14:03, Jan 5 2025
        {"Today", "Yesterday",
         {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
         DateStyle::MonthDay, "", "", ""},
        // Japanese: 1月5日 14:03, 2025年1月5日
        {"\u4ECA\u65E5", "\u6628\u65E5", {}, DateStyle::Cjk, "\u6708", "\u65E5", "\u5E74"},
        // French: 5 janv. 14:03, 5 janv. 2025
        {"Aujourd\u2019hui", "Hier",
         {"janv.", "f\u00E9vr.", "mars", "avr.", "mai", "juin", "juil.", "ao\u00FBt", "sept.", "oct.", "nov.",
          "d\u00E9c."},
         DateStyle::DayMonth, "", "", ""},
        // German: 5. Jan. 14:03, 5. Jan. 2025
        {"Heute", "Gestern",
         {"Jan.", "Feb.", "M\u00E4rz", "Apr.", "Mai", "Juni", "Juli", "Aug.", "Sept.", "Okt.", "Nov.", "Dez."},
         DateStyle::DayDotMonth, "", "", ""},
        // Italian: 5 gen 14:03, 5 gen 2025
        {"Oggi", "Ieri", {"gen", "feb", "mar", "apr", "mag", "giu", "lug", "ago", "set", "ott", "nov", "dic"},
         DateStyle::DayMonth, "", "", ""},
        // Spanish: 5 ene 14:03, 5 ene 2025
        {"Hoy", "Ayer", {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sept", "oct", "nov", "dic"},
         DateStyle::DayMonth, "", "", ""},
        // Chinese: 1月5日 14:03, 2025年1月5日
        {"\u4ECA\u5929", "\u6628\u5929", {}, DateStyle::Cjk, "\u6708", "\u65E5", "\u5E74"},
        // Korean: 1월 5일 14:03, 2025년 1월 5일
        {"\uC624\uB298", "\uC5B4\uC81C", {}, DateStyle::Cjk, "\uC6D4 ", "\uC77C", "\uB144 "},
    };
    static_assert(sizeof(kStyles) / sizeof(kStyles[0]) == (size_t)Language::Count, "a date style per language");
    const DateStyle& st = kStyles[(int)UiLanguage()];

    char out[64];
    const bool sameYear = when.year == now.year;
    if (!dayOnly && sameYear && whenInfo.yday == nowInfo.yday)
        snprintf(out, sizeof(out), "%s %02d:%02d", st.Today, when.hour, when.minute);
    else if (!dayOnly && sameYear && whenInfo.yday + 1 == nowInfo.yday)
        snprintf(out, sizeof(out), "%s %02d:%02d", st.Yesterday, when.hour, when.minute);
    else
    {
        char date[40];
        const char* month = st.Order == DateStyle::Cjk ? "" : st.Months[(when.month + 11) % 12];
        switch (st.Order)
        {
        case DateStyle::MonthDay: snprintf(date, sizeof(date), "%s %d", month, when.day); break;
        case DateStyle::DayMonth: snprintf(date, sizeof(date), "%d %s", when.day, month); break;
        case DateStyle::DayDotMonth: snprintf(date, sizeof(date), "%d. %s", when.day, month); break;
        case DateStyle::Cjk:
            snprintf(date, sizeof(date), "%d%s%d%s", when.month, st.MonthMark, when.day, st.DayMark);
            break;
        }
        if (!dayOnly && sameYear)
            snprintf(out, sizeof(out), "%s %02d:%02d", date, when.hour, when.minute);
        else if (st.Order == DateStyle::Cjk)
            snprintf(out, sizeof(out), "%d%s%s", when.year, st.YearMark, date);
        else
            snprintf(out, sizeof(out), "%s %d", date, when.year);
    }
    return out;
}

std::string FormatWhen(u64 utc)
{
    return FormatMoment(utc, false);
}

std::string FormatDay(u64 utc)
{
    return FormatMoment(utc, true);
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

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

#ifndef SWITCH2_UTIL_H
#define SWITCH2_UTIL_H

#include <string>
#include <vector>

#include <switch/types.h>

namespace Switch2
{

// Frontend data (BIOS/firmware, log, last directory) lives here.
constexpr const char* kDataDir = "sdmc:/switch/melonDS-NX2";

// The ROM browser starts here when there is no remembered directory.
constexpr const char* kDefaultRomDir = "sdmc:/roms/nds";

// Reads the process's core mask and the start time. Call once at startup.
void UtilInit();

// kDataDir + "/" + name.
std::string DataPath(const std::string& name);

bool FileExists(const std::string& path);
bool DirExists(const std::string& path);

// Creates the directory and its parents. Returns true if it exists afterwards.
bool MakeDirs(const std::string& path);

// In the data directory: renames name to previous, in place of the old
// previous (the logs of the run before). False when there was no name.
bool KeepPreviousFile(const std::string& name, const std::string& previous);

// Time since UtilInit().
u64 TimeUS();
u64 TimeMS();

// The file name part of a path. For a ROM in a zip ("pack.zip|sub/Game.nds",
// Archive.h), the ROM's own name ("Game.nds").
std::string FileNameOf(const std::string& path);

// The folder a ROM is in, without the last '/'. For a ROM in a zip, the
// zip's folder.
std::string FolderOfROM(const std::string& romPath);

// A file next to a ROM, named as the ROM with another extension (".mch"
// gives <ROM name>.mch), as the Qt frontend names them. For a ROM in a zip,
// in the zip's folder, named as the ROM inside (also as the Qt frontend).
std::string PathForROM(const std::string& romPath, const char* extension);

// The save file of a ROM: <ROM name>.sav next to it.
std::string SavePathForROM(const std::string& romPath);

// Seconds since 1970-01-01 UTC from the Switch's clock; 0 if it cannot be read.
u64 UTCNow();

// A moment (seconds since 1970 UTC) in the Switch's local time, as
// "Today 21:04", "Yesterday 21:04" or "Nov 18 21:04" ("Nov 18 2025" in an
// earlier year); empty for 0.
std::string FormatWhen(u64 utc);

// Its day with the year, as "Nov 18 2025"; empty for 0.
std::string FormatDay(u64 utc);

// A day of any year, as "Nov 18".
std::string FormatMonthDay(int month, int day);

// A CPU core for a new worker thread, in turn among the cores this process
// may use other than the main thread's. -2 (the default core) if there is none.
int NextWorkerCore();

// The core for low-priority background threads that mostly wait on the SD
// card (the save writer): the first core NextWorkerCore() hands out, which
// the log writer takes at startup. Does not change NextWorkerCore()'s turn.
int BackgroundCore();

// The cores this process may use, and the main thread's core, as found by
// UtilInit().
u64 ProcessCoreMask();
int MainThreadCore();

// True on the thread that called UtilInit() (the main / emulation thread).
bool IsMainThread();

// Time the main thread spent blocked in the Platform semaphores, in system
// ticks, and how many times it blocked. The core's software 3D renderer is
// their only user, so this is the time spent waiting for its render thread.
void AddMainThreadWait(u64 ticks);
u64 MainThreadWaitTicks();
u64 MainThreadWaitCount();

// Threads whose CPU time is reported once a second (see Perf.cpp). Only the
// main thread uses this list.
struct ThreadInfo
{
    std::string Name;
    Handle ThreadHandle;
    int Core;
    u64 LastTicks;   // CPU time at the last report, set by Perf
    bool HaveLast;
};
void RegisterThread(const char* name, Handle handle, int core);
void UnregisterThread(Handle handle);
std::vector<ThreadInfo>& RegisteredThreads();

}

#endif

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

#include "SaveManager.h"

#include <algorithm>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "Platform.h"
#include "SafeFile.h"
#include "Util.h"

using namespace melonDS;
using melonDS::Platform::Log;
using melonDS::Platform::LogLevel;

namespace Switch2
{

// The file is written once the game has not changed the save for this long,
// so that a save it writes in many pieces is complete first. The Qt frontend
// and melonDS Android wait two seconds too.
constexpr u64 kFlushDelayMS = 2000;

// How often the writer thread looks for changes to write.
constexpr s64 kPollIntervalNS = 100'000'000;

constexpr int kWriterPriority = 0x3B; // as the log writer: below every emulation thread
constexpr size_t kWriterStackSize = 0x10000;

// TimeMS() for TimeAtLastFlushRequest, in which 0 means nothing is pending.
static u64 Timestamp()
{
    return std::max<u64>(TimeMS(), 1);
}

SaveManager::SaveManager(const std::string& path, const std::string& backupPath)
    : Path(path), BackupPath(backupPath)
{
    mutexInit(&SecondaryBufferLock);

    if (Path.empty())
        return;

    Running = true;
    const int core = BackgroundCore();
    Result rc = threadCreate(&Writer, ThreadEntry, this, nullptr, kWriterStackSize, kWriterPriority, core);
    if (R_SUCCEEDED(rc))
    {
        rc = threadStart(&Writer);
        if (R_FAILED(rc))
            threadClose(&Writer);
    }

    if (R_FAILED(rc))
    {
        Running = false;
        Log(LogLevel::Error, "Could not start the save writer thread (0x%x); the save is written only when the game ends\n", rc);
        return;
    }

    WriterStarted = true;
    RegisterThread("save", Writer.handle, core);
    Log(LogLevel::Info, "save writer thread on core %d, priority 0x%x; it writes %s %.1f s after the last change\n",
        core, kWriterPriority, Path.c_str(), kFlushDelayMS / 1000.0);
}

SaveManager::~SaveManager()
{
    Finish();
}

bool SaveManager::Finish()
{
    if (Finished)
        return !Failing;
    Finished = true;

    // Take this frame's changes too, then stop the writer thread and write
    // whatever it has not written yet.
    CheckFlush();

    if (WriterStarted)
    {
        Running = false;
        UnregisterThread(Writer.handle);
        threadWaitForExit(&Writer);
        threadClose(&Writer);
    }

    FlushSecondaryBuffer(false);
    return !Failing;
}

void SaveManager::RequestFlush(const u8* savedata, u32 savelen, u32 writeoffset, u32 writelen)
{
    if (!savedata || savelen == 0)
        return;

    // The core passes the write's length modulo the save size
    // (CartRetail::SPIRelease), so a write that covers the whole save in one
    // command arrives as length 0. Take everything then, as for a new size.
    if (Length != savelen || writelen == 0 || writeoffset >= savelen)
    {
        if (Length != savelen)
        {
            Length = savelen;
            Buffer = std::make_unique<u8[]>(Length);
        }
        memcpy(Buffer.get(), savedata, Length);
    }
    else if (writeoffset + writelen > savelen)
    {
        // The write wrapped around the end of the save.
        u32 len = savelen - writeoffset;
        memcpy(&Buffer[writeoffset], &savedata[writeoffset], len);
        len = writelen - len;
        if (len > savelen)
            len = savelen;
        memcpy(&Buffer[0], &savedata[0], len);
    }
    else
    {
        memcpy(&Buffer[writeoffset], &savedata[writeoffset], writelen);
    }

    FlushRequested = true;
}

void SaveManager::CheckFlush()
{
    if (!FlushRequested)
        return;

    mutexLock(&SecondaryBufferLock);

    if (SecondaryBufferLength != Length)
    {
        SecondaryBufferLength = Length;
        SecondaryBuffer = std::make_unique<u8[]>(SecondaryBufferLength);
    }
    memcpy(SecondaryBuffer.get(), Buffer.get(), Length);

    FlushRequested = false;
    FlushVersion++;
    TimeAtLastFlushRequest = Timestamp();

    mutexUnlock(&SecondaryBufferLock);
}

void SaveManager::DropSame()
{
    if (!FlushRequested || Path.empty())
        return;
    FILE* f = fopen(Path.c_str(), "rb");
    bool same;
    if (f)
    {
        // The file may be longer than the save: the core takes only this much.
        std::vector<u8> file(Length);
        same = fread(file.data(), 1, Length, f) == Length && memcmp(file.data(), Buffer.get(), Length) == 0;
        fclose(f);
    }
    else
    {
        same = NoSuchFile(Path, errno) &&
               std::all_of(Buffer.get(), Buffer.get() + Length, [](u8 b) { return b == 0xFF; });
    }
    if (same)
        FlushRequested = false;
}

void SaveManager::ThreadEntry(void* arg)
{
    static_cast<SaveManager*>(arg)->Run();
}

void SaveManager::Run()
{
    for (;;)
    {
        svcSleepThread(kPollIntervalNS);

        if (!Running)
            return;

        // Wait until the game has stopped writing for a while, so that the
        // file gets the whole save.
        const u64 last = TimeAtLastFlushRequest;
        if (last == 0 || TimeMS() < last + kFlushDelayMS)
            continue;

        FlushSecondaryBuffer(true);
    }
}

bool SaveManager::CopyBackup()
{
    // Whole: a GBA save is at most 128 KB (and 16 bytes).
    FILE* in = fopen(Path.c_str(), "rb");
    if (!in)
    {
        if (NoSuchFile(Path, errno))
            return true; // nothing to keep yet
        Log(LogLevel::Error, "save: cannot open %s for its backup\n", Path.c_str());
        return false;
    }
    std::vector<u8> data;
    u8 chunk[16384];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), in)) > 0)
        data.insert(data.end(), chunk, chunk + n);
    const bool readOK = !ferror(in);
    fclose(in);
    if (!readOK)
    {
        Log(LogLevel::Error, "save: cannot read %s for its backup\n", Path.c_str());
        return false;
    }
    const bool ok = ReplaceFile(BackupPath, data.data(), data.size());
    Log(ok ? LogLevel::Info : LogLevel::Error, "save: %s %s (%zu bytes) before the first write\n",
        ok ? "kept a copy of" : "could not copy", Path.c_str(), data.size());
    return ok;
}

void SaveManager::FlushSecondaryBuffer(bool retryOnFailure)
{
    // A copy of its own to write, so that the emulation thread (CheckFlush)
    // does not wait for the card. Only one thread at a time comes here: the
    // writer, or the destructor after it.
    mutexLock(&SecondaryBufferLock);

    // Nothing to write, or the file already holds this copy.
    if (!SecondaryBuffer || FlushVersion == PreviousFlushVersion || Path.empty())
    {
        mutexUnlock(&SecondaryBufferLock);
        return;
    }

    const std::vector<u8> data(SecondaryBuffer.get(), SecondaryBuffer.get() + SecondaryBufferLength);
    const u32 version = FlushVersion;
    mutexUnlock(&SecondaryBufferLock);

    // Without its backup the file stays as it is.
    if (!BackupPath.empty() && !BackupDone)
        BackupDone = CopyBackup();

    const u64 start = TimeUS();
    const bool ok = (BackupPath.empty() || BackupDone) && ReplaceFile(Path, data.data(), data.size());

    Failing = !ok;

    mutexLock(&SecondaryBufferLock);
    if (ok)
    {
        Log(LogLevel::Info, "Wrote save %s (%zu bytes, changed in %u frames) in %.2f ms\n",
            Path.c_str(), data.size(), version - PreviousFlushVersion, (TimeUS() - start) / 1000.0);
        PreviousFlushVersion = version;
        // Changed again meanwhile: CheckFlush has set the time for that.
        if (FlushVersion == version)
            TimeAtLastFlushRequest = 0;
    }
    else if (retryOnFailure)
    {
        // Keep the changes pending; the writer thread tries again later.
        Log(LogLevel::Error, "Could not write save %s; trying again in %.1f s\n",
            Path.c_str(), kFlushDelayMS / 1000.0);
        TimeAtLastFlushRequest = Timestamp();
    }
    else
    {
        Log(LogLevel::Error, "Could not write save %s\n", Path.c_str());
    }
    mutexUnlock(&SecondaryBufferLock);
}

}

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

#ifndef SWITCH2_SAVEMANAGER_H
#define SWITCH2_SAVEMANAGER_H

#include <atomic>
#include <memory>
#include <string>

#include <switch.h>

namespace Switch2
{

// Keeps a save file up to date from a thread of its own. This is the save
// handling of melonDS Android (app/src/main/cpp/SaveManager.cpp in
// rafaelvcaetano/melonDS-android), which is the Qt frontend's SaveManager
// moved onto plain threads:
//
// - RequestFlush (emulation thread, from Platform::WriteNDSSave) copies the
//   bytes the game wrote into Buffer.
// - CheckFlush (emulation thread, once per frame) copies Buffer into
//   SecondaryBuffer if it changed, and starts the countdown again.
// - The writer thread writes SecondaryBuffer to the file once the game has
//   not changed the save for kFlushDelayMS. A game writes its save in many
//   small pieces; this turns them into one file write, and the emulation
//   thread does not wait for it.
// - Finish, or the destructor, writes whatever is still pending.
//
// The file is replaced as a whole (ReplaceFile): a full card, or the console
// going off meanwhile, does not leave a part of a save.
//
// Create and destroy it on the emulation (main) thread.
//
// With a backup path, the writer first copies the file as it was to that
// path, once, before its first write (the GBA slot's saves, which other
// games and emulators share). While that copy cannot be made, the file is not
// written.
class SaveManager
{
public:
    explicit SaveManager(const std::string& path, const std::string& backupPath = "");
    ~SaveManager();

    SaveManager(const SaveManager&) = delete;
    SaveManager& operator=(const SaveManager&) = delete;

    const std::string& GetPath() const { return Path; }

    // Both on the emulation thread.
    void RequestFlush(const u8* savedata, u32 savelen, u32 writeoffset, u32 writelen);
    void CheckFlush();
    // Before CheckFlush: what was asked for since the last one need not be
    // written if the file already holds it, or there is no file and it is an
    // empty save.
    void DropSame();

    // Whether the last try to write the file failed. The writer thread tries
    // again every kFlushDelayMS meanwhile.
    bool IsFailing() const { return Failing; }
    // Stops the writer thread and writes what is still pending, once. False
    // if that failed: those changes are lost.
    bool Finish();

private:
    static void ThreadEntry(void* arg);
    void Run();
    // Writes SecondaryBuffer if it holds changes the file does not have.
    void FlushSecondaryBuffer(bool retryOnFailure);
    // Copies the file at Path to BackupPath (writer side). True if there is
    // nothing to copy.
    bool CopyBackup();

    std::string Path;
    std::string BackupPath;
    bool BackupDone = false; // writer side

    // Emulation thread only.
    std::unique_ptr<u8[]> Buffer;
    u32 Length = 0;
    bool FlushRequested = false;

    // Guarded by SecondaryBufferLock, which the writer thread holds only to
    // take its copy.
    ::Mutex SecondaryBufferLock;
    std::unique_ptr<u8[]> SecondaryBuffer;
    u32 SecondaryBufferLength = 0;
    u32 FlushVersion = 0;         // copies CheckFlush has made
    u32 PreviousFlushVersion = 0; // the copy the file holds

    // When CheckFlush last copied changes (TimeMS), or 0 if nothing is pending.
    std::atomic<u64> TimeAtLastFlushRequest {0};

    std::atomic<bool> Failing {false};

    std::atomic<bool> Running {false};
    bool WriterStarted = false;
    bool Finished = false;
    ::Thread Writer;
};

}

#endif

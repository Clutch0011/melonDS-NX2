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

#ifndef SWITCH2_UPDATER_H
#define SWITCH2_UPDATER_H

#include <atomic>
#include <functional>
#include <string>

#include <switch.h>

#include "Http.h"
#include "ReleaseFeed.h"

namespace Switch2
{

// Replaces this app with a newer release from GitHub, when the player has
// asked for it. The file is downloaded into memory and checked (the SHA-256
// GitHub has for it, this app's name, the release's version, built for the
// Switch 2), written next to the app, read back, and only then takes the
// app's place.
//
// The version before stays beside it as "<name>.old.nro", which the homebrew
// menu lists, until the new one has shown its menu. If that never happens,
// starting the old one by hand puts it back in its place. A line about what
// is under way is in the data folder meanwhile (update.txt), so the console
// can go off at any point: there is always one of the two to start.
class Updater
{
public:
    // The app's own file: argv[0].
    explicit Updater(const std::string& ownPath);
    ~Updater() { Stop(); }
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    // The highest version in the list that is newer than this app and has a
    // file to install; null when there is none. Never a pre-release.
    static const Release* Newer(const ReleaseList& list);

    // At the start of the app: what became of the last update.
    enum class Outcome
    {
        None,
        Installed, // this is the new version, for the first time
        PutBack,   // this is the version before, started by hand: it is in its place again
    };
    // version: the one that was to be installed.
    Outcome Recover(std::string& version);
    // The menu has been on the screen for a moment: this version works, and
    // the one before is removed.
    void MenuReached();

    enum class Step { None, Downloading, Writing, Installed, Failed };
    enum class Problem
    {
        None,
        OwnFile,   // not found, or not this app's
        NoRoom,    // on the card
        Download,  // it did not come, or not to its end
        WrongFile, // it is not what the release says
        Card,      // it could not be written, or not take the app's place
    };
    struct View
    {
        Step Now = Step::None;
        Problem Failed = Problem::None;
        float Progress = 0; // of all of it, 0 to 1
        bool Busy() const { return Now == Step::Downloading || Now == Step::Writing; }
    };
    View Look();

    // Installs a release in the background. Main thread, as the rest here.
    void Start(const Release& release);
    // Ends it, and leaves everything as it was: Look then says None. Too
    // late once the file takes the app's place (it is then Installed).
    void Cancel();
    // After Failed: back to None.
    void Forget();
    // The same as Cancel, and waits for the end.
    void Stop();

    // After Installed: the new version starts when this app ends. False when
    // the loader has no such way.
    bool PrepareRestart();

    // What an .nro says about itself.
    struct NroInfo
    {
        std::string Name, Version;
        bool Switch2 = false; // built for it (libounce's record, "OUN0")
    };
    using Reader = std::function<bool(u64 offset, void* out, size_t length)>;
    // False when it is none, or not whole.
    static bool ReadNro(const Reader& read, u64 fileSize, NroInfo& out);
    // Below, equal to or above 0, as a is older, the same or newer. By
    // numbers ("4.10" is above "4.9"); "5.0-beta" is below "5.0".
    static int CompareVersions(const std::string& a, const std::string& b);

private:
    static void ThreadEntry(void* arg);
    void Run();
    Problem Install();
    Problem Download(u8* data);
    Problem Write(const std::string& path, const u8* data);
    Problem Replace(const std::string& fresh);
    bool Quit() const { return CancelFlag.Cancelled(); }

    std::string Own;

    // What is to be installed; the worker's from Start on.
    Release Wanted;
    Thread Worker = {};
    bool Running = false; // main thread: Worker is there, maybe done
    Http::Canceller CancelFlag;
    std::atomic<Step> Now {Step::None};
    std::atomic<Problem> Failed {Problem::None};
    std::atomic<float> Progress {0};

    std::string OldPath; // for MenuReached; "" when there is nothing to remove
};

}

#endif

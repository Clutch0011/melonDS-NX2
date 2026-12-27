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

#ifndef SWITCH2_RELEASEFEED_H
#define SWITCH2_RELEASEFEED_H

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <switch.h>

#include "Http.h"

namespace Switch2
{

// A published version of this app.
struct Release
{
    std::string Version; // "4.1": the tag without its v
    u64 Published = 0;   // seconds since 1970 UTC
    bool Prerelease = false;
    std::string Notes;   // the whole text on GitHub, Markdown
    // The app itself. No Url: the release has none.
    std::string FileUrl;
    u64 FileSize = 0;
    std::string FileSha256; // hex, small letters; "" when GitHub has none
};
using ReleaseList = std::vector<Release>; // the newest first

// The app's releases on GitHub: one request brings the notes and the files
// of all of them. The last answer stays in the data folder (releases.cache),
// so that the notes can also be read offline, and a request with its ETag
// brings nothing when nothing is new (GitHub counts that as one, too, of the
// 60 an hour it answers for one address). Nothing goes out before Refresh().
class ReleaseFeed
{
public:
    ReleaseFeed();
    ~ReleaseFeed() { Stop(); }

    // Asks GitHub in the background, unless that is under way or it has
    // answered already: once per run of the app is enough for the notes and
    // for the new version (again: ask in any case). Main thread.
    void Refresh(bool again = false);
    // Ends what is under way. Main thread.
    void Stop();

    enum class Problem
    {
        None,
        Offline,    // the Switch has no connection
        NoAnswer,   // no connection to GitHub
        TooMany,    // GitHub's limit for one internet address: some providers share one among many homes
        BadAnswer,  // GitHub said something else
    };
    struct View
    {
        std::shared_ptr<const ReleaseList> List; // null: never seen
        bool Loading = false;
        Problem Failed = Problem::None; // of the last try
        // Changes whenever List does.
        u32 Generation = 0;
    };
    View Look();

    // GitHub's answer as a list. False when it is not one.
    static bool Parse(const std::string& json, ReleaseList& out);

private:
    static void ThreadEntry(void* arg);
    void Run();
    void LoadCache();
    void SaveCache(const std::string& body);
    void Publish(ReleaseList&& list);
    Problem Ask();

    Thread Worker = {};
    bool Running = false;           // main thread: Worker is there, maybe done
    std::atomic<bool> Busy {false}; // it is at work
    Http::Canceller Cancel;

    Mutex Lock;
    std::shared_ptr<const ReleaseList> List;
    Problem Last = Problem::None;
    u32 Generation = 0;
    bool Answered = false; // GitHub has, in this run

    // The worker's only.
    bool CacheRead = false;
    std::string ETag; // of List
};

}

#endif

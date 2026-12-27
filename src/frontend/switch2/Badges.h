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

#ifndef SWITCH2_BADGES_H
#define SWITCH2_BADGES_H

#include <atomic>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <switch.h>

#include "Http.h"

namespace Switch2
{

// The achievements' pictures, from RetroAchievements' server for them: 64x64
// PNGs of about 8 KB, each asked for when it is to be shown, and kept while
// the game runs (16 KB each). A thread of its own, so that a server that does not answer holds up nothing else (an
// achievement on its way to the account least of all).
class Badges
{
public:
    Badges();
    ~Badges() { Stop(); }
    Badges(const Badges&) = delete;
    Badges& operator=(const Badges&) = delete;

    struct Picture
    {
        std::atomic<bool> Ready {false}; // the rest is there, and stays as it is
        std::atomic<bool> Failed {false}; // it does not come
        int Width = 0, Height = 0;
        std::vector<u8> Pixels; // RGBA
    };

    // The picture at this address: not Ready at first, and never when it does
    // not come (offline, no such picture); asking again half a minute later
    // tries once more. Main thread.
    std::shared_ptr<const Picture> Get(const std::string& url);
    // Lets go of the pictures kept so far (another game). Main thread.
    void Forget() { Kept.clear(); }
    // Ends what is under way. Main thread.
    void Stop();

    // A PNG into out, which is then Ready. False when it is none.
    static bool Decode(const std::string& png, Picture& out);

private:
    struct Job
    {
        std::string Url;
        std::shared_ptr<Picture> Out;
    };

    struct Entry
    {
        std::shared_ptr<Picture> Image;
        u64 AskedAtMS = 0;
    };

    static void ThreadEntry(void* arg);
    void Run();
    void Load(Http::Client& client, const Job& job);

    std::unordered_map<std::string, Entry> Kept; // by address

    Thread Worker = {};
    bool Running = false;
    Http::Canceller Cancel;
    Mutex Lock;
    CondVar Wake;
    bool Quit = false;
    std::deque<Job> Queue;
};

}

#endif

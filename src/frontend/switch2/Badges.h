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
#include <map>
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
// the game runs (16 KB each). A thread of its own, so that a server that does
// not answer holds up nothing else (an achievement on its way to the account
// least of all). It takes up to 0.6 s for each, most of it waiting: several
// at the same time, and what is on the screen now before what was.
//
// The PNGs also stay on the SD card, for the next time and for a start
// without a connection: those of a game together in one file, as a card gives
// each file 32 KB or more, and takes long to make hundreds of them. A picture
// never changes on the server (another one gets another address).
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
        std::atomic<u64> WantedMS {0};    // when Get gave it last
        int Width = 0, Height = 0;
        std::vector<u8> Pixels; // RGBA
    };

    // The game whose pictures are asked for from now on, by its file on the
    // card; empty: none is kept. Lets go of the other game's. Main thread.
    void Open(const std::string& file);
    // The picture at this address: not Ready at first, and never when it does
    // not come (offline, no such picture); asking again half a minute later
    // tries once more. Those asked for last come first: ask each frame while
    // it is to be seen. Main thread.
    std::shared_ptr<const Picture> Get(const std::string& url);
    // Has the thread get those that the card does not have yet, while Get
    // wants none; when the server does not answer it leaves the rest for
    // another time. Main thread.
    void Fetch(std::vector<std::string> urls);
    // Lets go of the pictures in memory (the game has ended). Main thread.
    void Forget() { Kept.clear(); }
    // Ends what is under way. Main thread.
    void Stop();

    // A PNG into out, which is then Ready. False when it is none.
    static bool Decode(const std::string& png, Picture& out);

private:
    struct Job
    {
        std::string Url; // or the file to open, without Out
        std::shared_ptr<Picture> Out;
    };

    // Under way at the server.
    struct Loading
    {
        std::string Url;
        std::vector<std::shared_ptr<Picture>> Out; // none: for the card alone
    };

    struct Entry
    {
        std::shared_ptr<Picture> Image;
        u64 AskedAtMS = 0;
    };

    bool StartWorker();
    static void ThreadEntry(void* arg);
    void Run();
    Job TakeWanted(); // from Queue, which has one; Lock is held
    // On the thread, as Stored and what goes with it. Begin: from the card, or
    // it asks the server; false when that cannot be. Step waits for the server
    // a moment, and takes what has come; false when it does not answer.
    bool Begin(const std::string& url, const std::shared_ptr<Picture>& out);
    bool Step();
    void DropLoading();
    void ReadStored(const std::string& file);
    void WriteStored();

    std::unordered_map<std::string, Entry> Kept; // by address
    std::string Opened; // the last Open's file

    std::string File; // empty: none
    std::map<std::string, std::string> Stored; // the PNGs, by the last part of their address
    size_t StoredBytes = 0;
    bool Changed = false; // since the file was written
    std::unique_ptr<Http::Group> Server; // while there is something to ask, and a little longer
    std::vector<Loading> Under;
    int Fetched = 0; // of Fetch's, since the thread had nothing to do

    Thread Worker = {};
    bool Running = false;
    Http::Canceller Cancel;
    Mutex Lock;
    CondVar Wake;
    bool Quit = false;
    std::deque<Job> Queue;
    std::deque<std::string> Later; // Fetch's
    u32 LaterOf = 0;               // goes up with each Open
};

}

#endif

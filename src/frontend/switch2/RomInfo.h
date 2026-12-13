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

#ifndef SWITCH2_ROMINFO_H
#define SWITCH2_ROMINFO_H

#include <atomic>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <switch.h>

namespace Switch2
{

// What the ROM list shows of a ROM file: from its header and banner.
struct RomInfo
{
    // The banner's title languages, in the banner's order.
    enum Language { Japanese, English, French, German, Italian, Spanish, Chinese, Korean, Languages };

    bool Valid = false;    // a DS ROM header was read
    bool HasIcon = false;
    std::string Titles[Languages]; // UTF-8, lines split by '\n'; empty if the banner has none
    char GameCode[5] = {};
    bool DSi = false;      // DSi-enhanced or DSi-only
    u64 FileSize = 0;      // the ROM's size (unzipped, for a ROM in a zip)
    // A .zip file rather than a ROM: the DS ROMs in it.
    bool IsZip = false;
    int ZipRoms = 0;       // how many; -1 when it cannot be read as a zip
    std::string ZipFirst;  // the first one's name in the zip
    u8 Icon[32 * 32 * 4] = {}; // RGBA, palette entry 0 transparent
};

namespace Archive { class Zip; }

// ROM details for the list, read on a background thread so that opening a
// folder never waits on the SD card, and kept in a cache file
// (romcache.bin in the data folder) so that the next visit is immediate.
// A cached entry is shown at once and checked against the file's size and
// time in the background. Paths may be .zip files (the ROMs in them) and
// ROMs in zips ("pack.zip|Game.nds", checked against the zip's size and
// time); a zip with one ROM brings that ROM's details along.
class RomInfoCache
{
public:
    RomInfoCache();
    ~RomInfoCache();

    void Start();
    // Joins the thread and writes the cache file if it changed.
    void Stop();

    // Copies the file's details and returns true when they are known;
    // otherwise moves the file to the front of the queue and returns false.
    bool Get(const std::string& path, RomInfo& out);

    // A ROM with this game code among those known, or "" (a game's settings
    // are kept by its code, Config::GameKey).
    std::string PathOfCode(const std::string& code);

    // Queues files to read in the background, in this order.
    void Queue(const std::vector<std::string>& paths);

    // Changes whenever details arrive, so that the list knows to ask again.
    u32 Generation() const { return Gen.load(std::memory_order_acquire); }

private:
    struct Entry
    {
        RomInfo Info;
        u64 StatSize = 0;          // the file's size when read (the zip's, for a ROM in one)
        u64 MTime = 0;
        u8 RawIcon[512 + 32] = {}; // as in the banner, for the cache file
        bool Verified = false;     // checked against the file in this session
    };

    static void ThreadEntry(void* arg);
    void Run();
    void Process(const std::string& path);
    // The worker's open zip, kept while it reads several ROMs of one zip;
    // nullptr if it cannot be opened.
    Archive::Zip* OpenZip(const std::string& path, u64 size, u64 mtime);
    void LoadFile();
    void SaveFile();
    void Enqueue(const std::string& path, bool front);

    ::Thread Worker = {};
    std::unique_ptr<Archive::Zip> WorkerZip; // the worker's only
    u64 WorkerZipSize = 0, WorkerZipTime = 0;
    bool Started = false;
    bool Quit = false;

    ::Mutex Lock = {};
    ::CondVar Wake = {};
    std::deque<std::string> Pending;
    std::unordered_set<std::string> Queued;
    std::unordered_map<std::string, Entry> Entries;
    bool Dirty = false;
    std::atomic<u32> Gen {0};
};

}

#endif

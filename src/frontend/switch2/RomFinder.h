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

#ifndef SWITCH2_ROMFINDER_H
#define SWITCH2_ROMFINDER_H

#include <deque>
#include <string>
#include <vector>

#include <switch/types.h>

namespace Switch2
{

// The DS ROMs and zips in a folder and in all the folders below it, for the
// search in the game list. It looks for some milliseconds a frame, on the
// main thread, so that the picture goes on also over a card full of files.
// The nearest folders come first.
class RomFinder
{
public:
    RomFinder() = default;
    ~RomFinder() { Stop(); }
    RomFinder(const RomFinder&) = delete;
    RomFinder& operator=(const RomFinder&) = delete;

    void Start(const std::string& dir);
    void Stop();
    bool Busy() const { return Dir || !Folders.empty(); }
    // Goes on for about budgetUS, and adds the paths of what it finds.
    void Step(u64 budgetUS, std::vector<std::string>& found);

private:
    std::deque<std::string> Folders; // to look into
    std::string Folder;              // the open one
    void* Dir = nullptr;             // its DIR
    u64 StartUS = 0, WorkUS = 0, WorstUS = 0; // for the log
    int FolderCount = 0, FileCount = 0;
};

}

#endif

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

#include "RomFinder.h"

#include <algorithm>
#include <dirent.h>
#include <strings.h>

#include "Archive.h"
#include "Log.h"
#include "Util.h"

namespace Switch2
{

namespace
{

// The console's own folders at the card's root: thousands of files, no ROMs.
bool IsSystemFolder(const std::string& parent, const char* name)
{
    return parent.size() >= 2 && !parent.compare(parent.size() - 2, 2, ":/") &&
           (!strcasecmp(name, "Nintendo") || !strcasecmp(name, "emuMMC"));
}

}

void RomFinder::Start(const std::string& dir)
{
    Stop();
    Folders.push_back(dir);
    StartUS = TimeUS();
    WorkUS = WorstUS = 0;
    FolderCount = FileCount = 0;
}

void RomFinder::Stop()
{
    if (Dir)
        closedir((DIR*)Dir);
    Dir = nullptr;
    Folders.clear();
}

void RomFinder::Step(u64 budgetUS, std::vector<std::string>& found)
{
    if (!Busy())
        return;
    const u64 start = TimeUS();
    while (Busy() && TimeUS() - start < budgetUS)
    {
        if (!Dir)
        {
            Folder = std::move(Folders.front());
            Folders.pop_front();
            Dir = opendir(Folder.c_str());
            FolderCount += Dir != nullptr;
            continue;
        }
        const struct dirent* e = readdir((DIR*)Dir);
        if (!e)
        {
            closedir((DIR*)Dir);
            Dir = nullptr;
            continue;
        }
        if (e->d_name[0] == '.')
            continue;
        const std::string path = Folder + (Folder.back() == '/' ? "" : "/") + e->d_name;
        if (e->d_type == DT_DIR)
        {
            if (!IsSystemFolder(Folder, e->d_name))
                Folders.push_back(path);
        }
        else if (Archive::IsZipName(path) || Archive::IsRomName(path))
        {
            found.push_back(path);
            FileCount++;
        }
    }
    const u64 took = TimeUS() - start;
    WorkUS += took;
    WorstUS = std::max(WorstUS, took);
    if (!Busy())
        LogPrint("search: %d folders, %d ROMs and zips in %.1f ms (%.1f ms of work, at most %.1f ms a frame)\n",
                 FolderCount, FileCount, (TimeUS() - StartUS) / 1e3, WorkUS / 1e3, WorstUS / 1e3);
}

}

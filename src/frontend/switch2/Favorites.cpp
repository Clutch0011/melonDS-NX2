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

#include "Favorites.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "Log.h"
#include "SafeFile.h"

namespace Switch2
{

void Favorites::Load()
{
    Roms.clear();
    Readable = RecoverFile(Path);
    FILE* f = Readable ? fopen(Path.c_str(), "r") : nullptr;
    if (!f)
    {
        Readable = Readable && NoSuchFile(Path, errno);
        if (!Readable)
            LogPrint("favorites: the file cannot be read, and stays as it is\n");
        return;
    }
    char line[1100];
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\r\n")] = '\0';
        if (*line)
            Roms.insert(line);
    }
    Readable = !ferror(f);
    fclose(f);
}

bool Favorites::Toggle(const std::string& rom)
{
    if (!Readable || rom.empty())
        return false;
    std::set<std::string> roms = Roms;
    if (!roms.erase(rom))
        roms.insert(rom);
    std::string text;
    for (const std::string& path : roms)
        text += path + "\n";
    if (!ReplaceFile(Path, text.data(), text.size()))
    {
        LogPrint("favorites: cannot write the file\n");
        return false;
    }
    Roms = std::move(roms);
    return true;
}

}

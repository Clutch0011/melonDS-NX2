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

#include "Resume.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "Lang.h"
#include "Log.h"
#include "SafeFile.h"
#include "SaveStates.h"
#include "Util.h"
#include "xxhash/xxhash.h"

namespace Switch2
{
namespace Resume
{

namespace
{

// What follows the picture in the .thumb:
//   0  "NX2R"
//   4  u32 version (1)
//   8  u32 the ROM's checksum
//  12  u32 length of the GBA ROM's path
//  16  u64 hash of the save file, u64 of the GBA game's (0: no file)
//  32  the GBA ROM's path
constexpr char kMagic[4] = {'N', 'X', '2', 'R'};
constexpr u32 kVersion = 1;
constexpr size_t kHeaderSize = 32;

// Of a file's contents, 0 if there is no such file. False if it cannot be read.
bool HashFile(const std::string& path, u64& hash)
{
    hash = 0;
    if (!RecoverFile(path))
        return false;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return NoSuchFile(path, errno);
    std::vector<u8> data;
    u8 chunk[16384];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0)
        data.insert(data.end(), chunk, chunk + n);
    const bool ok = !ferror(f);
    fclose(f);
    hash = XXH3_64bits(data.data(), data.size());
    return ok;
}

bool HashSaves(const std::string& romPath, const std::string& gbaRom, u64& save, u64& gba)
{
    gba = 0;
    return HashFile(SavePathForROM(romPath), save) && (gbaRom.empty() || HashFile(SavePathForROM(gbaRom), gba));
}

}

std::string PathFor(const std::string& romPath)
{
    return PathForROM(romPath, ".mlr");
}

Place Look(const std::string& romPath)
{
    Place place;
    const u64 start = TimeUS();
    std::vector<u8> more;
    SaveStates::SlotInfo info = SaveStates::ReadInfo(PathFor(romPath), &more);
    if (!info.Exists)
        return place;
    u32 version = 0, pathLength = 0;
    u64 saveThen = 0, gbaThen = 0;
    if (more.size() >= kHeaderSize && memcmp(more.data(), kMagic, 4) == 0)
    {
        memcpy(&version, &more[4], 4);
        memcpy(&place.Checksum, &more[8], 4);
        memcpy(&pathLength, &more[12], 4);
        memcpy(&saveThen, &more[16], 8);
        memcpy(&gbaThen, &more[24], 8);
    }
    if (version != kVersion || pathLength != more.size() - kHeaderSize)
    {
        LogPrint("resume: what belongs to %s is missing; not used\n", FileNameOf(PathFor(romPath)).c_str());
        return place;
    }
    place.ClosedAt = info.SavedAt;
    place.Picture = std::move(info.Picture);
    place.GbaRom.assign((const char*)&more[kHeaderSize], pathLength);
    u64 save = 0, gba = 0;
    const bool same = HashSaves(romPath, place.GbaRom, save, gba) && save == saveThen && gba == gbaThen;
    place.Is = same ? Place::Kind::Ready : Place::Kind::SaveChanged;
    LogPrint("resume: %s %s (%.1f ms)\n", FileNameOf(PathFor(romPath)).c_str(),
             same ? "is there" : "does not go with the save file any more", (TimeUS() - start) / 1000.0);
    return place;
}

bool Keep(const std::string& romPath, const melonDS::Savestate& state, const Place& place, std::string& err)
{
    const std::string path = PathFor(romPath);
    u64 save = 0, gba = 0;
    if (!HashSaves(romPath, place.GbaRom, save, gba))
    {
        err = TF("Could not read %s", FileNameOf(SavePathForROM(romPath)).c_str());
        Forget(romPath);
        return false;
    }
    // Without the .thumb there is no place: the earlier one's must not stand
    // beside this state, should this be cut off.
    remove(SaveStates::ThumbPath(path).c_str());
    if (!SaveStates::WriteState(path, state, err))
    {
        Forget(romPath);
        return false;
    }
    const u32 pathLength = (u32)place.GbaRom.size();
    std::vector<u8> more(kHeaderSize + pathLength);
    memcpy(&more[0], kMagic, 4);
    memcpy(&more[4], &kVersion, 4);
    memcpy(&more[8], &place.Checksum, 4);
    memcpy(&more[12], &pathLength, 4);
    memcpy(&more[16], &save, 8);
    memcpy(&more[24], &gba, 8);
    if (pathLength)
        memcpy(&more[kHeaderSize], place.GbaRom.data(), pathLength);
    if (!SaveStates::WriteThumb(path, place.ClosedAt, place.Picture.empty() ? nullptr : place.Picture.data(), more))
    {
        err = T("The file could not be written (is the SD card full?)");
        Forget(romPath);
        return false;
    }
    return true;
}

void Forget(const std::string& romPath)
{
    const std::string path = PathFor(romPath);
    const bool there = FileExists(path);
    if (!SaveStates::DeleteState(path))
        LogPrint("resume: cannot delete %s\n", path.c_str());
    else if (there)
        LogPrint("resume: deleted %s\n", FileNameOf(path).c_str());
}

}

}

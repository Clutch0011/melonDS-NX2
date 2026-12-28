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

#include "SaveStates.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "Lang.h"
#include "Log.h"
#include "Savestate.h"
#include "Util.h"

namespace Switch2
{
namespace SaveStates
{

namespace
{

// The thumbnail file: a header, then the picture.
//   0  "NX2T"
//   4  u32 version (1)
//   8  u64 saved at, seconds since 1970 UTC
//  16  u64 the state file's size when it was saved
//  24  u32 width, u32 height
//  32  width x height RGBA, then what else WriteThumb was given
// The state's size tells a thumbnail from one of an older state that
// another program replaced (the Qt frontend writes only the state).
constexpr char kMagic[4] = {'N', 'X', '2', 'T'};
constexpr u32 kVersion = 1;
constexpr size_t kHeaderSize = 32;
constexpr size_t kPictureSize = (size_t)kThumbWidth * kThumbHeight * 4;
constexpr size_t kMostMore = 4096;

constexpr char kProgressMagic[] = "RCHV";
// Of a state and of each of its sections (Savestate.cpp): the magic, then the
// length at 4, which includes the header.
constexpr u32 kStateHeader = 16, kSectionHeader = 16;

bool Stat(const std::string& path, u64& size, u64& mtime)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return false;
    size = (u64)st.st_size;
    mtime = (u64)st.st_mtime;
    return true;
}

// Whether the whole of a state is in the file: the core's header ("MELN", two
// u16 versions, u32 length) has the file's size.
bool IsWholeState(const std::string& path, u64 size)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    u8 header[12];
    u32 length = 0;
    const bool read = fread(header, sizeof(header), 1, f) == 1;
    fclose(f);
    if (!read || memcmp(header, "MELN", 4) != 0)
        return false;
    memcpy(&length, header + 8, 4);
    return length == size;
}

// For a slot without its file. Whether it has it now.
bool Recover(const std::string& path)
{
    const std::string temp = TempPath(path);
    u64 size = 0, mtime = 0;
    if (!Stat(temp, size, mtime) || !IsWholeState(temp, size))
        return false; // none, or cut off while it was written
    const bool ok = rename(temp.c_str(), path.c_str()) == 0;
    LogPrint("save state: saving %s was cut off; %s\n", path.c_str(), ok ? "put in its place" : "could not be renamed");
    if (ok)
        remove(ThumbPath(path).c_str()); // the picture is the old state's
    return ok;
}

}

std::string StatePath(const std::string& romPath, int slot)
{
    const char ext[] = {'.', 'm', 'l', (char)('0' + slot), '\0'};
    return PathForROM(romPath, ext);
}

std::string ThumbPath(const std::string& statePath)
{
    return statePath + ".thumb";
}

std::string TempPath(const std::string& statePath)
{
    return statePath + ".tmp";
}

SlotInfo ReadSlot(const std::string& romPath, int slot)
{
    return ReadInfo(StatePath(romPath, slot));
}

SlotInfo ReadInfo(const std::string& path, std::vector<u8>* more)
{
    SlotInfo info;
    if (more)
        more->clear();
    u64 size = 0, mtime = 0;
    if (!Stat(path, size, mtime) && !(Recover(path) && Stat(path, size, mtime)))
        return info;
    info.Exists = true;
    info.SavedAt = mtime;

    FILE* f = fopen(ThumbPath(path).c_str(), "rb");
    if (!f)
        return info;
    u8 header[kHeaderSize];
    u32 version = 0, width = 0, height = 0;
    u64 savedAt = 0, stateSize = 0;
    if (fread(header, sizeof(header), 1, f) == 1 && memcmp(header, kMagic, 4) == 0)
    {
        memcpy(&version, header + 4, 4);
        memcpy(&savedAt, header + 8, 8);
        memcpy(&stateSize, header + 16, 8);
        memcpy(&width, header + 24, 4);
        memcpy(&height, header + 28, 4);
        if (version == kVersion && stateSize == size)
        {
            info.SavedAt = savedAt;
            if (width == (u32)kThumbWidth && height == (u32)kThumbHeight)
            {
                info.Picture.resize(kPictureSize);
                if (fread(info.Picture.data(), kPictureSize, 1, f) != 1)
                    info.Picture.clear();
            }
            if (more && fseek(f, (long)(kHeaderSize + (u64)width * height * 4), SEEK_SET) == 0)
            {
                more->resize(kMostMore);
                more->resize(fread(more->data(), 1, kMostMore, f));
            }
        }
    }
    fclose(f);
    return info;
}

bool WriteState(const std::string& path, const melonDS::Savestate& state, std::string& err)
{
    // A whole new file, then in place of the old one (the SD card's file
    // system does not replace on rename). Cut off in between, the new one is
    // found again by ReadInfo.
    const u64 start = TimeUS();
    const std::string temp = TempPath(path);
    FILE* f = fopen(temp.c_str(), "wb");
    if (!f)
    {
        err = T("Cannot write next to the ROM");
        LogPrint("save state: cannot create %s\n", temp.c_str());
        return false;
    }
    const bool written = fwrite(state.Buffer(), state.Length(), 1, f) == 1;
    const bool closed = fclose(f) == 0;
    const u64 wrote = TimeUS();
    if (!written || !closed)
    {
        remove(temp.c_str());
        err = T("The file could not be written (is the SD card full?)");
        LogPrint("save state: writing %s failed\n", temp.c_str());
        return false;
    }
    remove(path.c_str());
    if (rename(temp.c_str(), path.c_str()) != 0)
    {
        err = T("The file could not be renamed");
        LogPrint("save state: cannot rename %s\n", temp.c_str());
        return false;
    }
    LogPrint("save state: %s, %u KB, written in %.1f ms (%.1f MB/s), renamed in %.1f ms\n", FileNameOf(path).c_str(),
             state.Length() / 1024, (wrote - start) / 1000.0,
             state.Length() / 1048576.0 / std::max(1e-6, (wrote - start) / 1e6), (TimeUS() - wrote) / 1000.0);
    return true;
}

bool WriteThumb(const std::string& statePath, u64 savedAt, const u8* picture, const std::vector<u8>& more)
{
    u64 size = 0, mtime = 0;
    if (!Stat(statePath, size, mtime))
        return false;
    FILE* f = fopen(ThumbPath(statePath).c_str(), "wb");
    if (!f)
        return false;
    u8 header[kHeaderSize] = {};
    const u32 width = picture ? kThumbWidth : 0, height = picture ? kThumbHeight : 0;
    memcpy(header, kMagic, 4);
    memcpy(header + 4, &kVersion, 4);
    memcpy(header + 8, &savedAt, 8);
    memcpy(header + 16, &size, 8);
    memcpy(header + 24, &width, 4);
    memcpy(header + 28, &height, 4);
    bool ok = fwrite(header, sizeof(header), 1, f) == 1;
    if (ok && picture)
        ok = fwrite(picture, kPictureSize, 1, f) == 1;
    if (ok && !more.empty())
        ok = fwrite(more.data(), more.size(), 1, f) == 1;
    ok = fclose(f) == 0 && ok;
    if (!ok)
        remove(ThumbPath(statePath).c_str());
    return ok;
}

bool DeleteSlot(const std::string& romPath, int slot)
{
    return DeleteState(StatePath(romPath, slot));
}

bool DeleteState(const std::string& path)
{
    remove(TempPath(path).c_str()); // first: it would take the state's place
    remove(ThumbPath(path).c_str());
    return remove(path.c_str()) == 0 || !FileExists(path);
}

void AddProgress(melonDS::Savestate& state, const std::vector<u8>& progress)
{
    if (progress.empty())
        return;
    u32 size = (u32)progress.size();
    state.Section(kProgressMagic);
    state.Var32(&size);
    state.VarArray(const_cast<u8*>(progress.data()), size); // only read: the state is being made
}

// Not with Savestate::Section, for which a state without it is a broken one.
const u8* FindProgress(const void* state, u32 length, u32& size)
{
    const u8* data = static_cast<const u8*>(state);
    size = 0;
    for (u32 at = kStateHeader; at < length && length - at >= kSectionHeader;)
    {
        u32 section;
        memcpy(&section, data + at + 4, sizeof(section));
        if (section < kSectionHeader || section > length - at)
            break;
        if (memcmp(data + at, kProgressMagic, 4) == 0)
        {
            const u32 room = section - kSectionHeader;
            u32 bytes = 0;
            if (room >= sizeof(bytes))
                memcpy(&bytes, data + at + kSectionHeader, sizeof(bytes));
            if (bytes == 0 || bytes > room - sizeof(bytes))
                break;
            size = bytes;
            return data + at + kSectionHeader + sizeof(bytes);
        }
        at += section;
    }
    return nullptr;
}

}

}

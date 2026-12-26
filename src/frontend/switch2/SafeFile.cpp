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

#include "SafeFile.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "Log.h"

namespace Switch2
{

namespace
{

// Names of this app's own: the player may keep a "Game.sav.old".
std::string NewName(const std::string& path) { return path + ".nx2new"; }
std::string OldName(const std::string& path) { return path + ".nx2old"; }

// The size of a file, or -1 if there is none.
long long SizeOf(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) ? (long long)st.st_size : -1;
}

// opened: whether the file could be opened at all.
bool WriteWhole(const std::string& path, const char* mode, const void* data, size_t length, bool& opened)
{
    FILE* f = fopen(path.c_str(), mode);
    opened = f != nullptr;
    if (!f)
        return false;
    bool ok = length == 0 || fwrite(data, length, 1, f) == 1;
    ok = fflush(f) == 0 && ok;
    fsync(fileno(f)); // to the card before any rename; its result does not matter (Config::Save)
    ok = fclose(f) == 0 && ok;
    return ok && SizeOf(path) == (long long)length;
}

// With a little more, for the file system's own use.
bool HasRoomFor(const std::string& path, size_t length)
{
    const size_t device = path.find(":/");
    const std::string root = device == std::string::npos ? "/" : path.substr(0, device + 2);
    struct statvfs st;
    if (statvfs(root.c_str(), &st) != 0)
        return true; // not known
    return (unsigned long long)st.f_bavail * st.f_frsize > length + 1024 * 1024;
}

}

bool ReplaceFile(const std::string& path, const void* data, size_t length)
{
    const std::string fresh = NewName(path), old = OldName(path);
    // If it cannot put the file back, the old contents stay where they are
    // until the new ones have the file's name.
    RecoverFile(path);

    bool opened = false;
    if (!WriteWhole(fresh, "wb", data, length, opened))
    {
        const int error = errno;
        remove(fresh.c_str());
        // No room for a second copy (or for its name): in place, if that
        // needs no room. Not after another error: the card may be failing,
        // and the old contents are still whole.
        const bool room = opened && HasRoomFor(path, length);
        LogPrint("save: cannot write %s (%s)%s\n", fresh.c_str(), strerror(error),
                 room ? "" : "; no room for a second copy");
        if (room || SizeOf(path) != (long long)length)
            return false;
        const bool ok = WriteWhole(path, "r+b", data, length, opened);
        LogPrint("save: %s %s in place\n", ok ? "wrote" : "could not write", path.c_str());
        return ok;
    }

    const bool replaces = SizeOf(path) >= 0;
    if (replaces && rename(path.c_str(), old.c_str()) != 0)
    {
        LogPrint("save: cannot move %s aside (%s)\n", path.c_str(), strerror(errno));
        remove(fresh.c_str());
        return false;
    }
    if (rename(fresh.c_str(), path.c_str()) != 0)
    {
        LogPrint("save: cannot rename %s (%s)\n", fresh.c_str(), strerror(errno));
        // If the old file cannot come back either, both stay for RecoverFile.
        if (!replaces || rename(old.c_str(), path.c_str()) == 0)
            remove(fresh.c_str());
        return false;
    }
    if (replaces)
        remove(old.c_str());
    return true;
}

bool RecoverFile(const std::string& path)
{
    const std::string fresh = NewName(path), old = OldName(path);
    const long long freshSize = SizeOf(fresh), oldSize = SizeOf(old);
    if (freshSize < 0 && oldSize < 0)
        return true;

    // Cut off between the two renames: the new contents were all written
    // before the first one. The old ones if the size speaks against that.
    if (SizeOf(path) < 0 && oldSize >= 0)
    {
        const bool useFresh = freshSize == oldSize;
        const bool ok = rename((useFresh ? fresh : old).c_str(), path.c_str()) == 0;
        LogPrint("save: writing %s was cut off last time; %s %s\n", path.c_str(),
                 ok ? "put back" : "could not put back", useFresh ? "the new contents" : "the ones before");
        if (!ok)
            return false; // both stay
    }
    else
        LogPrint("save: writing %s was cut off last time; removed what was left\n", path.c_str());

    // The file is whole, or there never was one and the new one may not be.
    remove(fresh.c_str());
    remove(old.c_str());
    return true;
}

bool NoSuchFile(const std::string& path, int error)
{
    if (error == ENOENT)
        return true;

    // Also the error for a name the card cannot hold (a zip's ROM can have a
    // '?' in its name): there is no such file then either. The folder tells.
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos)
        return false;
    const bool root = slash == 0 || path[slash - 1] == ':'; // "sdmc:/" keeps its slash
    const std::string folder = path.substr(0, root ? slash + 1 : slash);
    const std::string name = path.substr(slash + 1);

    DIR* dir = opendir(folder.c_str());
    if (!dir)
        return errno == ENOENT;
    bool listed = false;
    errno = 0;
    while (struct dirent* entry = readdir(dir))
    {
        if (strcasecmp(entry->d_name, name.c_str()) == 0) // as on the card
        {
            listed = true;
            break;
        }
        errno = 0;
    }
    const bool whole = errno == 0 || errno == ENOENT; // to the end, not to an error
    closedir(dir);
    return !listed && whole;
}

}

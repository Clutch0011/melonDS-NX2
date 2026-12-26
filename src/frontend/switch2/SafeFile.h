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

#ifndef SWITCH2_SAFEFILE_H
#define SWITCH2_SAFEFILE_H

#include <stddef.h>
#include <string>

namespace Switch2
{

// Replaces a file that must not be lost (a save, the firmware) as a whole:
// the new contents go to a file of their own next to it, and only when they
// are all on the card does that take the old file's place. A full card, or
// the console going off at any point, leaves the old contents or the new
// ones, never a part.
//
// The SD card's file system does not replace on rename, so the old file is
// first moved aside (".nx2old") and comes back if the new one (".nx2new")
// cannot take its place. RecoverFile() finishes what was cut off in between.
//
// When there is no room for a second copy, a file of the same size is
// written over in place, which needs no room: the change is then kept, but a
// cut-off write can leave a part.
//
// False if the contents could not be written.
bool ReplaceFile(const std::string& path, const void* data, size_t length);

// Before a file that ReplaceFile() writes is read: if the last ReplaceFile()
// was cut off (the console went off), puts the file back in place, and
// removes what is left over. Not while ReplaceFile() may run for the file.
//
// False if the file could not be put back: its contents are on the card, but
// under the other names, and the file is not there. It must not count as one
// that never was.
bool RecoverFile(const std::string& path);

// After fopen() of a file failed with this error (errno): whether that is
// because there is no such file. False if it is there, or may be: it must
// not pass for none then, or new contents would take its place. (stat()
// cannot tell: on the console it opens the file as well.)
bool NoSuchFile(const std::string& path, int error);

}

#endif

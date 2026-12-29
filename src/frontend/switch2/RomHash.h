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

#ifndef SWITCH2_ROMHASH_H
#define SWITCH2_ROMHASH_H

#include <string>
#include <vector>

#include <switch/types.h>

namespace Switch2
{

// What RetroAchievements may know a DS ROM by, of a file that is not running:
// the same as Emulator::RomHashes once it does. Only the parts of the file
// that count are read (the header, both programs and the icon; of a deflated
// ROM in a zip, up to the last of them), so this takes far less than loading
// the game does, but still too long for the main thread. One thread at a time.
//
// romPath: also a ROM in a zip (Archive::Split). bios7: the path of the ARM7
// BIOS, whose table is the key to an encrypted secure area; empty without one.
// Empty when it cannot be read or is no DS ROM.
std::vector<std::string> HashesOfRom(const std::string& romPath, const std::string& bios7);

// Makes a ROM's encrypted secure area (0x800 bytes at the ARM9 program's
// place, idCode: the game code at 0x0C of the header) what a decrypted dump
// has there, with the table of the ARM7 BIOS file. False, and the area as it
// was, without that file, when it is not the DS's, or when the area does not
// come out right. For the game that runs too (Emulator::HashDecrypted), whose
// console may not have that BIOS.
bool DecryptSecureArea(u8* area, u32 idCode, const std::string& bios7Path);

}

#endif

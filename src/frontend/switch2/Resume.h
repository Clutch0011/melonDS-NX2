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

#ifndef SWITCH2_RESUME_H
#define SWITCH2_RESUME_H

#include <string>
#include <vector>

#include <switch/types.h>

namespace melonDS { class Savestate; }

namespace Switch2
{

// Going on where a game was closed (Settings > Emulation > Resume). When a
// game ends, a state of it is written next to the ROM as the save state slots
// are, but apart from them: <ROM name>.mlr, one for each game, with its
// .thumb. The next start can load it.
//
// A state holds the cartridge's save as well, and loading one puts that into
// the save file. So the .thumb also tells what the save files were like when
// the game had ended, and the place is not offered once they are different:
// a save copied from another console, or one made since, must not be lost to
// it. The same for another ROM of the same name.
namespace Resume
{

struct Place
{
    enum class Kind
    {
        None,        // nothing was kept, or it is not whole
        Ready,       // the game can go on there
        SaveChanged, // a save file is another one now
    };
    Kind Is = Kind::None;
    u64 ClosedAt = 0;        // seconds since 1970 UTC, 0 if not known
    std::vector<u8> Picture; // of the top screen, as SaveStates::SlotInfo's; may be empty
    u32 Checksum = 0;        // Emulator::CartChecksum
    std::string GbaRom;      // the GBA game in the slot, whose save the state holds too
};

std::string PathFor(const std::string& romPath);

// What was kept of this ROM. Reads its save files: not while it runs.
Place Look(const std::string& romPath);

// Keeps the place, whose Is does not matter. After the game has ended: its
// save files must be as they stay. On failure returns false and sets err, and
// nothing is kept.
bool Keep(const std::string& romPath, const melonDS::Savestate& state, const Place& place, std::string& err);

// Deletes what was kept, if anything.
void Forget(const std::string& romPath);

}

}

#endif

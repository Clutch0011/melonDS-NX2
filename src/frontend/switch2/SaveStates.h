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

#ifndef SWITCH2_SAVESTATES_H
#define SWITCH2_SAVESTATES_H

#include <string>
#include <vector>

#include <switch/types.h>

namespace melonDS { class Savestate; }

namespace Switch2
{

// The save state slots of a game: files next to the ROM, named as the Qt
// frontend names them (<ROM name>.ml1 ... .ml8), so that states move
// between the two. Each has a small file of its own beside it
// (<ROM name>.ml1.thumb) with the time it was saved and a picture of the
// top screen; states without one (made by the Qt frontend) show the file's
// time and no picture.
namespace SaveStates
{

constexpr int kSlots = 8;
constexpr int kThumbWidth = 256, kThumbHeight = 192;

// slot is 1 ... kSlots.
std::string StatePath(const std::string& romPath, int slot);
std::string ThumbPath(const std::string& statePath);
// Where a new state is written before it takes the old one's place.
std::string TempPath(const std::string& statePath);

struct SlotInfo
{
    bool Exists = false;
    u64 SavedAt = 0;         // seconds since 1970 UTC, 0 if not known
    std::vector<u8> Picture; // kThumbWidth x kThumbHeight RGBA, empty if none
};

// Reads what the list of slots shows of one slot. If saving was cut off after
// the old state was removed and before the new one had its name, the new one
// gets it now.
SlotInfo ReadSlot(const std::string& romPath, int slot);
// The same of any state file; more: what WriteThumb was given with it, empty
// when the thumbnail is not this state's.
SlotInfo ReadInfo(const std::string& statePath, std::vector<u8>* more = nullptr);

// Writes a finished state: a whole new file first, which then takes the old
// one's place. On failure returns false and sets err.
bool WriteState(const std::string& statePath, const melonDS::Savestate& state, std::string& err);
// Writes the thumbnail file of a state just saved (picture: RGBA, or null
// for none), with more bytes after the picture if there are any. Returns
// false if it could not.
bool WriteThumb(const std::string& statePath, u64 savedAt, const u8* picture, const std::vector<u8>& more = {});

// Deletes the state, its thumbnail and what a cut-off save left.
bool DeleteSlot(const std::string& romPath, int slot);
bool DeleteState(const std::string& statePath);

// How far the game's achievements are (Achievements::SaveProgress), in a
// section of its own of the state: "RCHV", a u32 size and rcheevos's data, as
// melonDS for Android has it. A melonDS that does not know the section skips
// it. Before the console's own part, which ends the state.
void AddProgress(melonDS::Savestate& state, const std::vector<u8>& progress);
// The data in a whole state, or null if it has none (made by another version,
// or while no achievements were there).
const u8* FindProgress(const void* state, u32 length, u32& size);

}

}

#endif

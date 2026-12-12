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

#ifndef SWITCH2_GBAAUTO_H
#define SWITCH2_GBAAUTO_H

#include <string>

namespace Switch2
{

// GbaSlot's Auto: the add-on a DS game is known to use, as a GbaSlotChoice
// (Config.h), by the game's Config::GameKey. kGbaNone for every other game,
// for homebrew and for the firmware (an empty key).
int AutoGbaAddon(const std::string& gameKey);

// The name of a GbaSlot value (translated). For a game, Auto also says what
// it puts in: "Auto (Rumble Pak)", "Auto (Empty)". For all games (an empty
// key) it is Auto or Off.
std::string GbaSlotLabel(int value, const std::string& gameKey);

}

#endif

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

#ifndef SWITCH2_FAVORITES_H
#define SWITCH2_FAVORITES_H

#include <set>
#include <string>

namespace Switch2
{

// The ROMs that the player has marked, whatever folder they are in:
// favorites.txt in the data folder, a path on each line (for a ROM in a zip
// that in Archive::Join). A path that leads nowhere stays in the file: the
// card may be another one today.
class Favorites
{
public:
    explicit Favorites(std::string path) : Path(std::move(path)) {}

    void Load();
    bool Has(const std::string& rom) const { return Roms.count(rom) != 0; }
    const std::set<std::string>& All() const { return Roms; }
    // Marks a ROM, or takes that back, and replaces the file as a whole.
    // False if it could not be written: then nothing has changed.
    bool Toggle(const std::string& rom);

private:
    std::string Path;
    std::set<std::string> Roms;
    bool Readable = true; // false: a file that is there could not be read, and must stay
};

}

#endif

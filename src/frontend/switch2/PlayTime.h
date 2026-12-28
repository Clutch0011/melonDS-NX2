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

#ifndef SWITCH2_PLAYTIME_H
#define SWITCH2_PLAYTIME_H

#include <map>
#include <string>

#include <switch/types.h>

namespace Switch2
{

// How long the player has played each game, and when last: playtime.txt in
// the data folder, a line for each game with the seconds, the moment (seconds
// since 1970 UTC) and Config::GameKey, so that a ROM that is renamed or moved
// keeps its time, as it keeps its settings.
//
// It is the time on the player's clock while the game runs: fast-forward adds
// no more, and the in-game menu, sleep and the HOME menu add nothing.
class PlayTimes
{
public:
    struct Entry
    {
        u64 Seconds = 0;
        u64 LastAt = 0; // when it was started the last time, 0 if not known
    };

    explicit PlayTimes(std::string path) : Path(std::move(path)) {}

    void Load();

    // Nothing for a game that was never played. With the running game's time
    // up to now.
    Entry Of(const std::string& key) const;

    // A game starts, by its key. It counts from its first frame.
    void Start(const std::string& key);
    // After every frame of it, with TimeUS().
    void Frame(u64 nowUS);
    // The in-game menu has opened: until the next frame nothing counts.
    void Pause() { LastUS = 0; }
    void Stop();

    // Seconds of the running game that are not on the card yet.
    u64 Unsaved() const { return (RunningUS - SavedUS) / 1000000; }
    // False if it could not be written. The file is replaced as a whole.
    bool Save();

private:
    std::string Path;
    std::map<std::string, Entry> Games;
    bool Readable = true; // false: a file that is there could not be read, and must stay
    std::string Running;  // the key of the running game
    u64 LastUS = 0;       // its last frame, 0 if the next one counts nothing
    u64 RunningUS = 0;    // since it started
    u64 SavedUS = 0;      // of these, on the card
};

// "3 h 12 min", "12 min" or "Less than a minute", in the menus' language.
std::string FormatPlayTime(u64 seconds);

}

#endif

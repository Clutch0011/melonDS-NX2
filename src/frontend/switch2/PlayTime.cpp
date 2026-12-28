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

#include "PlayTime.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Lang.h"
#include "Log.h"
#include "SafeFile.h"
#include "Util.h"

namespace Switch2
{

// Longer than any frame of a game that runs: in between the console was
// asleep or showed the HOME menu.
constexpr u64 kLongestFrameUS = 1000000;

void PlayTimes::Load()
{
    Games.clear();
    Readable = RecoverFile(Path);
    FILE* f = Readable ? fopen(Path.c_str(), "r") : nullptr;
    if (!f)
    {
        Readable = Readable && NoSuchFile(Path, errno);
        if (!Readable)
            LogPrint("play time: the file cannot be read, and stays as it is\n");
        return;
    }
    char line[1100];
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\r\n")] = '\0';
        char* end;
        Entry e;
        e.Seconds = strtoull(line, &end, 10);
        if (end == line || *end != '\t')
            continue;
        const char* last = end + 1;
        e.LastAt = strtoull(last, &end, 10);
        if (end == last || *end != '\t' || !end[1])
            continue;
        Games[end + 1] = e;
    }
    Readable = !ferror(f);
    fclose(f);
}

PlayTimes::Entry PlayTimes::Of(const std::string& key) const
{
    const auto it = Games.find(key);
    Entry e = it == Games.end() ? Entry() : it->second;
    if (!Running.empty() && key == Running)
        e.Seconds += RunningUS / 1000000;
    return e;
}

void PlayTimes::Start(const std::string& key)
{
    Stop();
    if (key.empty())
        return;
    Running = key;
    Games[key].LastAt = UTCNow();
}

void PlayTimes::Frame(u64 nowUS)
{
    if (Running.empty())
        return;
    if (LastUS && nowUS > LastUS && nowUS - LastUS < kLongestFrameUS)
        RunningUS += nowUS - LastUS;
    LastUS = nowUS;
}

void PlayTimes::Stop()
{
    if (!Running.empty())
        Games[Running].Seconds += RunningUS / 1000000;
    Running.clear();
    LastUS = RunningUS = SavedUS = 0;
}

bool PlayTimes::Save()
{
    if (!Readable)
        return false;
    std::string text;
    for (const auto& [key, entry] : Games)
    {
        const Entry e = Of(key);
        text += std::to_string(e.Seconds) + "\t" + std::to_string(e.LastAt) + "\t" + key + "\n";
    }
    if (!ReplaceFile(Path, text.data(), text.size()))
    {
        LogPrint("play time: cannot write the file\n");
        return false;
    }
    SavedUS = RunningUS;
    return true;
}

std::string FormatPlayTime(u64 seconds)
{
    const int minutes = (int)(seconds / 60);
    if (minutes == 0)
        return T("Less than a minute");
    if (minutes < 60)
        return TF("%d min", minutes);
    return TF("%d h %d min", minutes / 60, minutes % 60);
}

}

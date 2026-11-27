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

#include "Lang.h"

#include <stdarg.h>
#include <stdio.h>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "Log.h"

namespace Switch2
{

namespace
{

struct Entry
{
    const char* English;
    const char* Translation;
};

#include "LangKorean.inc"

Language Current = Language::English;
std::unordered_set<std::string> Missing; // copies: T may get text that does not outlive the call
std::vector<std::string> MissingQueue;

const std::unordered_map<std::string_view, const char*>& Table(Language language)
{
    static std::unordered_map<std::string_view, const char*> korean;
    if (korean.empty())
        for (const Entry& e : kKorean)
            korean.emplace(e.English, e.Translation);
    (void)language;
    return korean;
}

}

Language UiLanguage()
{
    return Current;
}

void SetUiLanguage(Language language)
{
    Current = language;
}

Language SystemLanguage()
{
#ifdef __SWITCH__
    static int cached = -1;
    if (cached < 0)
    {
        cached = (int)Language::English;
        u64 code = 0;
        ::SetLanguage lang = SetLanguage_ENUS; // libnx's type, not our function
        if (R_SUCCEEDED(setInitialize()))
        {
            if (R_SUCCEEDED(setGetSystemLanguage(&code)) && R_SUCCEEDED(setMakeLanguage(code, &lang)) &&
                lang == SetLanguage_KO)
                cached = (int)Language::Korean;
            setExit();
        }
    }
    return (Language)cached;
#else
    return Language::English;
#endif
}

const char* T(const char* english)
{
    if (Current == Language::English || !english || !*english)
        return english;
    const auto& table = Table(Current);
    const auto it = table.find(english);
    if (it != table.end())
        return it->second;
    // Labels such as "ZL", "16:9" or "21 ms" read the same in every
    // language; text with a word in it is worth a note in the log.
    bool word = false;
    for (int run = 0, i = 0; english[i] && !word; i++)
    {
        run = (english[i] >= 'a' && english[i] <= 'z') ? run + 1 : 0;
        word = run >= 3;
    }
    if (word && Missing.insert(english).second)
    {
        MissingQueue.push_back(english);
        LogPrint("lang: no translation for \"%s\"\n", english);
    }
    return english;
}

std::string TF(const char* englishFormat, ...)
{
    const char* format = T(englishFormat);
    char buffer[512];
    va_list args;
    va_start(args, englishFormat);
    const int n = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (n < 0)
        return englishFormat;
    if ((size_t)n < sizeof(buffer))
        return buffer;
    std::string out(n, '\0');
    va_start(args, englishFormat);
    vsnprintf(out.data(), n + 1, format, args);
    va_end(args);
    return out;
}

std::vector<std::string> TakeMissingTranslations()
{
    std::vector<std::string> out;
    out.swap(MissingQueue);
    return out;
}

}

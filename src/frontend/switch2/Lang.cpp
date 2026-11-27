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

#include "LangJapanese.inc"
#include "LangFrench.inc"
#include "LangGerman.inc"
#include "LangItalian.inc"
#include "LangSpanish.inc"
#include "LangChinese.inc"
#include "LangKorean.inc"

struct TableDef
{
    const char* Name;
    const Entry* Entries; // none for English
    size_t Count;
};

#define LANG_TABLE(name, table) {name, table, sizeof(table) / sizeof(table[0])}
const TableDef kTables[] = {
    {"English", nullptr, 0},
    LANG_TABLE("Japanese", kJapanese),
    LANG_TABLE("French", kFrench),
    LANG_TABLE("German", kGerman),
    LANG_TABLE("Italian", kItalian),
    LANG_TABLE("Spanish", kSpanish),
    LANG_TABLE("Chinese", kChinese),
    LANG_TABLE("Korean", kKorean),
};
#undef LANG_TABLE
static_assert(sizeof(kTables) / sizeof(kTables[0]) == (size_t)Language::Count, "a table per language");

Language Current = Language::English;
std::unordered_set<std::string> Missing; // copies: T may get text that does not outlive the call
std::vector<std::string> MissingQueue;

// Built when the language is first used.
const std::unordered_map<std::string_view, const char*>& Table(Language language)
{
    static std::unordered_map<std::string_view, const char*> tables[(size_t)Language::Count];
    auto& table = tables[(size_t)language];
    const TableDef& def = kTables[(size_t)language];
    if (table.empty() && def.Count)
    {
        table.reserve(def.Count);
        for (size_t i = 0; i < def.Count; i++)
            table.emplace(def.Entries[i].English, def.Entries[i].Translation);
    }
    return table;
}

}

Language UiLanguage()
{
    return Current;
}

void SetUiLanguage(Language language)
{
    if (language == Current)
        return;
    Current = language;
    // Note the missing texts of the new language from the start.
    Missing.clear();
}

const char* LanguageName(Language language)
{
    return (size_t)language < (size_t)Language::Count ? kTables[(size_t)language].Name : "?";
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
            if (R_SUCCEEDED(setGetSystemLanguage(&code)) && R_SUCCEEDED(setMakeLanguage(code, &lang)))
            {
                switch (lang)
                {
                case SetLanguage_JA: cached = (int)Language::Japanese; break;
                case SetLanguage_FR:
                case SetLanguage_FRCA: cached = (int)Language::French; break;
                case SetLanguage_DE: cached = (int)Language::German; break;
                case SetLanguage_IT: cached = (int)Language::Italian; break;
                case SetLanguage_ES:
                case SetLanguage_ES419: cached = (int)Language::Spanish; break;
                case SetLanguage_ZHCN:
                case SetLanguage_ZHHANS: cached = (int)Language::Chinese; break;
                case SetLanguage_KO: cached = (int)Language::Korean; break;
                default: break; // English, and those we have no translation for
                }
                LogPrint("lang: system language %d (%.8s)\n", (int)lang, (const char*)&code);
            }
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

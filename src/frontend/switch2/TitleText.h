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

#ifndef SWITCH2_TITLETEXT_H
#define SWITCH2_TITLETEXT_H

#include <string>
#include <vector>

namespace Switch2
{

// Titles and file names as the game list puts them in order and searches
// them. No dependency on the console: docs/uitest/titletext.cpp tests it.
namespace TitleText
{

// UTF-8 text without what a reader does not look for: case, accents, wide
// Latin letters, hiragana or katakana. Korean syllables and accents that
// come in parts (file names from a Mac) are put together.
std::u32string Fold(const std::string& text);

// Order of two folded texts, as strcmp: numbers by their value ("2" before
// "10"), the rest by codepoint (digits, Latin, kana, kanji, Korean).
int Compare(const std::u32string& a, const std::u32string& b);

// What was typed in the search: a game is found when each word is in one of
// its texts, wherever, spaces and punctuation aside ("white 2" finds
// "Pokémon White Version 2"). A Korean initial stands for every syllable
// that begins with it ("ㅍㅋㅁ" finds "포켓몬").
class Words
{
public:
    Words() = default;
    explicit Words(const std::string& query);

    // Nothing to look for: only spaces and punctuation.
    bool Empty() const { return List.empty(); }
    // The texts: Letters of each.
    bool In(const std::vector<std::u32string>& texts) const;

private:
    std::vector<std::u32string> List;
};

// Folded text without spaces and punctuation, for Words::In.
std::u32string Letters(const std::string& text);

}

}

#endif

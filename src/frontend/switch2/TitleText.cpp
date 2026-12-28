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

#include "TitleText.h"

#include <algorithm>

namespace Switch2
{

namespace TitleText
{

namespace
{

// The next codepoint; a byte that is not UTF-8 stands for itself.
char32_t Next(const std::string& s, size_t& i)
{
    const unsigned char c = s[i++];
    const int more = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (!more || c >= 0xF8 || i + more > s.size())
        return c;
    char32_t cp = c & (0x3F >> more);
    for (int k = 0; k < more; k++)
    {
        const unsigned char d = s[i + k];
        if ((d & 0xC0) != 0x80)
            return c;
        cp = cp << 6 | (d & 0x3F);
    }
    i += more;
    return cp;
}

// U+00C0 to U+00FF without case and accent; '.' stays as it is.
constexpr char kLatin[] = "aaaaaa.ceeeeiiiidnooooo.ouuuuy..aaaaaa.ceeeeiiiidnooooo.ouuuuy.y";
static_assert(sizeof(kLatin) == 0x40 + 1);

bool IsKana(char32_t c) { return c >= 0x3041 && c <= 0x3096; }
bool IsSyllable(char32_t c) { return c >= 0xAC00 && c <= 0xD7A3; }
bool IsDigit(char32_t c) { return c >= '0' && c <= '9'; }

// Adds a codepoint, folded, to what is there: marks join the one before.
void Add(std::u32string& out, char32_t c)
{
    const char32_t last = out.empty() ? 0 : out.back();
    if (c == 0x3000)
        c = ' ';
    else if (c >= 0xFF01 && c <= 0xFF5E) // wide ASCII
        c -= 0xFEE0;
    else if (c >= 0x30A1 && c <= 0x30F6) // katakana
        c -= 0x60;

    if (c >= 'A' && c <= 'Z')
        out += c + 0x20;
    else if (c == 0xC6 || c == 0xE6)
        out += U"ae";
    else if (c == 0x152 || c == 0x153)
        out += U"oe";
    else if (c == 0xDF)
        out += U"ss";
    else if (c >= 0xC0 && c <= 0xFF && kLatin[c - 0xC0] != '.')
        out += (char32_t)kLatin[c - 0xC0];
    else if (c >= 0x300 && c <= 0x36F)
        ; // an accent of the letter before
    else if ((c == 0x3099 || c == 0x309A) && IsKana(last))
        out.back() = last == 0x3046 ? 0x3094 : last + (c - 0x3098); // voiced: the next one, or the one after
    else if (c >= 0x1161 && c <= 0x1175 && last >= 0x1100 && last <= 0x1112)
        out.back() = 0xAC00 + ((last - 0x1100) * 21 + (c - 0x1161)) * 28;
    else if (c >= 0x11A8 && c <= 0x11C2 && IsSyllable(last) && (last - 0xAC00) % 28 == 0)
        out.back() = last + (c - 0x11A7);
    else
        out += c;
}

// Spaces, punctuation and signs, which the search leaves out.
bool IsLetter(char32_t c)
{
    if (c < 0x80)
        return IsDigit(c) || (c >= 'a' && c <= 'z');
    return !(c < 0xC0 || c == 0xD7 || c == 0xF7 || (c >= 0x2000 && c <= 0x2BFF) || (c >= 0x3000 && c <= 0x3004) ||
             (c >= 0x3008 && c <= 0x3020) || c == 0x30FB || (c >= 0xFF5F && c <= 0xFF65) ||
             (c >= 0xFFE0 && c <= 0xFFFF));
}

// The initials of the Korean syllables, in their order.
constexpr char32_t kInitials[] = U"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ";

// Two initials that a keyboard joins, as at the end of a syllable.
constexpr char32_t kJoined[][4] = {U"ㄳㄱㅅ", U"ㄵㄴㅈ", U"ㄶㄴㅎ", U"ㄺㄹㄱ", U"ㄻㄹㅁ", U"ㄼㄹㅂ",
                                   U"ㄽㄹㅅ", U"ㄾㄹㅌ", U"ㄿㄹㅍ", U"ㅀㄹㅎ", U"ㅄㅂㅅ"};

bool Matches(char32_t typed, char32_t c)
{
    return typed == c || (typed >= 0x3131 && typed <= 0x314E && IsSyllable(c) &&
                          kInitials[(c - 0xAC00) / (21 * 28)] == typed);
}

}

std::u32string Fold(const std::string& text)
{
    std::u32string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();)
        Add(out, Next(text, i));
    return out;
}

int Compare(const std::u32string& a, const std::u32string& b)
{
    size_t i = 0, k = 0;
    while (i < a.size() && k < b.size())
    {
        if (IsDigit(a[i]) && IsDigit(b[k]))
        {
            // The longer number is the higher one, without its zeros.
            auto number = [](const std::u32string& s, size_t& at)
            {
                while (at < s.size() && s[at] == '0')
                    at++;
                const size_t start = at;
                while (at < s.size() && IsDigit(s[at]))
                    at++;
                return s.substr(start, at - start);
            };
            const std::u32string x = number(a, i), y = number(b, k);
            if (x.size() != y.size())
                return x.size() < y.size() ? -1 : 1;
            if (x != y)
                return x < y ? -1 : 1;
            continue;
        }
        if (a[i] != b[k])
            return a[i] < b[k] ? -1 : 1;
        i++, k++;
    }
    return (i < a.size()) - (k < b.size());
}

std::u32string Letters(const std::string& text)
{
    std::u32string s = Fold(text);
    s.erase(std::remove_if(s.begin(), s.end(), [](char32_t c) { return !IsLetter(c); }), s.end());
    return s;
}

Words::Words(const std::string& query)
{
    std::u32string word;
    for (const char32_t c : Fold(query) + U" ")
    {
        if (c == ' ')
        {
            if (!word.empty())
                List.push_back(word);
            word.clear();
            continue;
        }
        if (!IsLetter(c))
            continue;
        const auto joined = std::find_if(std::begin(kJoined), std::end(kJoined), [&](const char32_t* j) { return j[0] == c; });
        if (joined != std::end(kJoined))
            word.append(*joined + 1, 2);
        else
            word += c;
    }
}

bool Words::In(const std::vector<std::u32string>& texts) const
{
    return std::all_of(List.begin(), List.end(), [&](const std::u32string& word)
    {
        return std::any_of(texts.begin(), texts.end(), [&](const std::u32string& text)
        {
            return std::search(text.begin(), text.end(), word.begin(), word.end(),
                               [](char32_t c, char32_t typed) { return Matches(typed, c); }) != text.end();
        });
    });
}

}

}

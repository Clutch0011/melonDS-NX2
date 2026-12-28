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

#include "Json.h"

#include <stdlib.h>
#include <string.h>

namespace Switch2
{

struct Json::Reader
{
    const char* P;
    const char* End;

    // Deeper than any answer we read, and well within a thread's stack.
    static constexpr int kMaxDepth = 32;

    void Space()
    {
        while (P < End && (*P == ' ' || *P == '\t' || *P == '\n' || *P == '\r'))
            P++;
    }

    bool Take(char c)
    {
        if (P >= End || *P != c)
            return false;
        P++;
        return true;
    }

    bool Word(const char* word)
    {
        const size_t length = strlen(word);
        if ((size_t)(End - P) < length || memcmp(P, word, length) != 0)
            return false;
        P += length;
        return true;
    }

    bool Hex4(u32& out)
    {
        if (End - P < 4)
            return false;
        out = 0;
        for (int i = 0; i < 4; i++, P++)
        {
            const char c = *P;
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                              : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (digit < 0)
                return false;
            out = out << 4 | (u32)digit;
        }
        return true;
    }

    static void AddUtf8(std::string& out, u32 c)
    {
        if (c < 0x80)
            out += (char)c;
        else if (c < 0x800)
        {
            out += (char)(0xC0 | c >> 6);
            out += (char)(0x80 | (c & 0x3F));
        }
        else if (c < 0x10000)
        {
            out += (char)(0xE0 | c >> 12);
            out += (char)(0x80 | (c >> 6 & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
        else
        {
            out += (char)(0xF0 | c >> 18);
            out += (char)(0x80 | (c >> 12 & 0x3F));
            out += (char)(0x80 | (c >> 6 & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
    }

    bool ReadString(std::string& out)
    {
        if (!Take('"'))
            return false;
        while (P < End)
        {
            const char c = *P++;
            if (c == '"')
                return true;
            if ((unsigned char)c < 0x20)
                return false;
            if (c != '\\')
            {
                out += c;
                continue;
            }
            if (P >= End)
                return false;
            switch (const char e = *P++)
            {
            case '"':
            case '\\':
            case '/': out += e; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u':
            {
                u32 unit = 0;
                if (!Hex4(unit))
                    return false;
                if (unit >= 0xD800 && unit < 0xDC00) // the first half of a pair
                {
                    const char* after = P;
                    u32 low = 0;
                    if (Word("\\u") && Hex4(low) && low >= 0xDC00 && low < 0xE000)
                        unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                    else
                    {
                        P = after;
                        unit = 0xFFFD;
                    }
                }
                else if (unit >= 0xDC00 && unit < 0xE000)
                    unit = 0xFFFD;
                // A text ends at its first 0 everywhere else in the app.
                AddUtf8(out, unit ? unit : 0xFFFD);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool ReadNumber(double& out)
    {
        const char* start = P;
        auto digits = [&]() {
            const char* first = P;
            while (P < End && *P >= '0' && *P <= '9')
                P++;
            return P > first;
        };
        Take('-');
        if (!Take('0') && !digits())
            return false;
        if (Take('.') && !digits())
            return false;
        if (P < End && (*P == 'e' || *P == 'E'))
        {
            P++;
            if (!Take('+'))
                Take('-');
            if (!digits())
                return false;
        }
        out = strtod(std::string(start, P).c_str(), nullptr);
        return true;
    }

    bool ReadValue(Json& out, int depth)
    {
        Space();
        if (P >= End || depth > kMaxDepth)
            return false;
        switch (*P)
        {
        case '{':
        case '[':
        {
            const bool object = *P++ == '{';
            const char close = object ? '}' : ']';
            out.What = object ? Type::Object : Type::Array;
            Space();
            if (Take(close))
                return true;
            for (;;)
            {
                if (object)
                {
                    std::string name;
                    Space();
                    if (!ReadString(name))
                        return false;
                    Space();
                    if (!Take(':'))
                        return false;
                    out.Names.push_back(std::move(name));
                }
                out.Children.emplace_back();
                if (!ReadValue(out.Children.back(), depth + 1))
                    return false;
                Space();
                if (Take(close))
                    return true;
                if (!Take(','))
                    return false;
            }
        }
        case '"':
            out.What = Type::String;
            return ReadString(out.String);
        case 't':
        case 'f':
            out.What = Type::Bool;
            out.Value = *P == 't';
            return Word(*P == 't' ? "true" : "false");
        case 'n':
            return Word("null");
        default:
            out.What = Type::Number;
            return ReadNumber(out.Value);
        }
    }
};

bool Json::Parse(const std::string& text, Json& out)
{
    out = Json();
    Reader reader {text.data(), text.data() + text.size()};
    if (reader.ReadValue(out, 0))
    {
        reader.Space();
        if (reader.P == reader.End)
            return true;
    }
    out = Json();
    return false;
}

const Json& Json::operator[](const char* key) const
{
    static const Json none;
    for (size_t i = 0; i < Names.size(); i++)
        if (Names[i] == key)
            return Children[i];
    return none;
}

}

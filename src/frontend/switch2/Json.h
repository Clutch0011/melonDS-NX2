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

#ifndef SWITCH2_JSON_H
#define SWITCH2_JSON_H

#include <string>
#include <vector>

#include <switch/types.h>

namespace Switch2
{

// Reads JSON (RFC 8259): the answers of the servers the app asks. What is
// not there reads as nothing: a member that is missing, or of another type
// than asked for, is a null, "", 0, false or an empty list.
class Json
{
public:
    enum class Type : u8 { Null, Bool, Number, String, Array, Object };

    // False when the text is not JSON as a whole; out is then a null.
    static bool Parse(const std::string& text, Json& out);

    Type Kind() const { return What; }
    const Json& operator[](const char* key) const; // of an object
    const std::vector<Json>& Items() const { return Children; } // an array's, or an object's values
    const std::string& Text() const { return String; }          // UTF-8
    double Number() const { return What == Type::Number ? Value : 0; }
    bool True() const { return What == Type::Bool && Value != 0; }

private:
    struct Reader;

    Type What = Type::Null;
    double Value = 0;
    std::string String;
    std::vector<std::string> Names; // an object's, one per child
    std::vector<Json> Children;
};

}

#endif

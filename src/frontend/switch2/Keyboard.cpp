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

#include "Keyboard.h"

#include "Log.h"

#include <optional>
#include <string.h>
#include <vector>

#include <switch.h>

namespace Switch2
{

static std::optional<std::string> Typed;

void TypeForNextAsk(const std::string& text)
{
    Typed = text;
}

bool AskText(const char* header, const char* guide, const std::string& initial, int maxLength, TextKind kind,
             std::string& text)
{
    text.clear();
    if (Typed)
    {
        text = *Typed;
        Typed.reset();
        LogPrint("keyboard: typed over the link\n");
        return !text.empty();
    }
    SwkbdConfig keyboard;
    Result rc = swkbdCreate(&keyboard, 0);
    if (R_FAILED(rc))
    {
        LogPrint("keyboard: does not open (0x%x)\n", rc);
        return false;
    }
    if (kind == TextKind::Password)
        swkbdConfigMakePresetPassword(&keyboard);
    else
        swkbdConfigMakePresetDefault(&keyboard);
    if (kind == TextKind::Any)
        // The preset has Latin letters only, and SwkbdType_Normal no Korean.
        swkbdConfigSetType(&keyboard, SwkbdType_All);
    swkbdConfigSetHeaderText(&keyboard, header);
    swkbdConfigSetGuideText(&keyboard, guide);
    if (!initial.empty())
        swkbdConfigSetInitialText(&keyboard, initial.c_str());
    swkbdConfigSetReturnButtonFlag(&keyboard, 0); // one line
    swkbdConfigSetStringLenMin(&keyboard, 1);
    swkbdConfigSetStringLenMax(&keyboard, maxLength);
    std::vector<char> typed(maxLength * 4 + 1);
    rc = swkbdShow(&keyboard, typed.data(), typed.size());
    swkbdClose(&keyboard);
    if (R_SUCCEEDED(rc))
        text = typed.data();
    volatile char* p = typed.data();
    for (size_t i = 0; i < typed.size(); i++)
        p[i] = 0;
    LogPrint("keyboard: %s\n", R_FAILED(rc) ? "cancelled" : text.empty() ? "nothing entered" : "done");
    return !text.empty();
}

}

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

#ifndef SWITCH2_KEYBOARD_H
#define SWITCH2_KEYBOARD_H

#include <string>

namespace Switch2
{

// The console's own keyboard, over the whole screen, until the player is
// done; the app waits. header is above the field, guide in it while it is
// empty. initial: the text to start from. False when nothing was entered.
// Nothing of the text is ever logged.
enum class TextKind
{
    Latin,    // Latin letters only
    Any,      // the keyboards of all languages
    Password, // Latin letters, shown as dots
};
bool AskText(const char* header, const char* guide, const std::string& initial, int maxLength, TextKind kind,
             std::string& text);

// The USB test link: the next AskText answers with this at once, and the
// keyboard does not open (the PC could not close it).
void TypeForNextAsk(const std::string& text);

}

#endif

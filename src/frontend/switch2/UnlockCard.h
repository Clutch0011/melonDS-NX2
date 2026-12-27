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

#ifndef SWITCH2_UNLOCKCARD_H
#define SWITCH2_UNLOCKCARD_H

#include "Achievements.h"
#include "UiRender.h"

namespace Switch2
{

class UiFont;

// The message for an unlocked achievement, in the corner where a game's other
// messages are: its picture, its title and its points. Until the picture has
// come, and without one, a tick is in its place.
class UnlockCard
{
public:
    UnlockCard() = default;
    ~UnlockCard() { Clear(); }
    UnlockCard(const UnlockCard&) = delete;
    UnlockCard& operator=(const UnlockCard&) = delete;

    void Show(const Achievements::Message& message);
    bool Shown() const { return Message.Unlocked; }
    // Frees the picture (a GL texture).
    void Clear();

    // alpha: 1, or less while it goes.
    void Draw(UiRender& ui, UiFont& font, float alpha);

private:
    Achievements::Message Message;
    UiTexture Picture;
};

}

#endif

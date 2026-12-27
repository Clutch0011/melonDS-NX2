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

#ifndef SWITCH2_PROGRESSTAGS_H
#define SWITCH2_PROGRESSTAGS_H

#include <memory>
#include <string>
#include <vector>

#include "Achievements.h"
#include "UiRender.h"

namespace Switch2
{

class UiFont;

// The achievements in the lower right corner during a game: the pictures of
// those the player is in the middle of, next to each other, and above them for
// two seconds the one that has just come further, with a number and a bar.
// They fade in and out, so one that begins and fails all the time does not
// flicker.
class ProgressTags
{
public:
    ProgressTags() = default;
    ~ProgressTags() { Clear(); }
    ProgressTags(const ProgressTags&) = delete;
    ProgressTags& operator=(const ProgressTags&) = delete;

    // What there is now: before each Draw, also when there is nothing.
    void Update(const Achievements::Indicators& now, u64 nowMS);
    void Draw(UiRender& ui, UiFont& font);
    // All gone at once, with their pictures (GL textures).
    void Clear();

private:
    struct Tag
    {
        Achievements::Indicator What;
        UiTexture Picture;
        std::shared_ptr<const Badges::Picture> PictureOf;
        float Alpha = 0;
        bool Here = false; // else it goes
    };

    static void SetBadge(Tag& tag, const Achievements::Indicator& what);
    static void Drop(Tag& tag);
    static void DrawPicture(UiRender& ui, Tag& tag, float x, float y, float size, float alpha);

    std::vector<Tag> UnderWay;
    Tag Moved;
    float TextW = 0; // the widest of this one so far: its box does not shake
    float Raise = 0; // how far the pictures lift Moved, moving there
    u64 LastMS = 0;
    float Elapsed = 0; // seconds, of this frame
};

}

#endif

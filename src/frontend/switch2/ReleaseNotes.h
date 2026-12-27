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

#ifndef SWITCH2_RELEASENOTES_H
#define SWITCH2_RELEASENOTES_H

#include <string>
#include <vector>

#include <switch/types.h>

#include "ReleaseFeed.h"
#include "UiFont.h"

namespace Switch2
{

class UiRender;

// About > Check for updates: whether there is a newer version, and what
// changed in the latest one, as a text that scrolls. The notes are those of the release on GitHub (ReleaseFeed), in
// English as they were written there. Only the section about the changes is
// shown ("## 4.1"), not how to install or build it, and without its pictures.
class ReleaseNotes
{
public:
    ReleaseNotes(UiFont& font, ReleaseFeed& feed) : Font(font), Feed(feed) {}

    struct Area
    {
        float X = 0, Y = 0, W = 0, H = 0;
    };

    // From the start, and asks GitHub for what is new.
    void Open();
    bool Asking() { return Feed.Look().Loading; }
    // After a try that failed; Retry asks again.
    bool Failed();
    void Retry();

    // The title with what GitHub said: a newer version, none, or why it is
    // not known (noteRight: where that must end), and the text in the area.
    void Render(UiRender& ui, float titleX, float titleY, const Area& area, const std::string& newer, float noteRight);

    // For the buttons: a few lines up or down, or a page.
    void Move(int steps);
    void MovePage(int by);
    // For TouchScroll. The last position is that of the last Render.
    float Scroll = 0, ScrollTarget = 0;
    float MaxScroll() const { return Last; }

    // Markdown as far as release notes use it, without pictures (and tables
    // of them).
    struct Run
    {
        std::string Text;
        bool Bold = false;
    };
    struct Block
    {
        enum Kind { Heading, Paragraph, Bullet } What = Paragraph;
        int Level = 0;      // a bullet's, from 0
        std::string Marker; // a numbered item's "1."; "" for a dot
        std::vector<Run> Runs;
    };
    static std::vector<Block> ParseMarkdown(const std::string& text);
    // The part of a release's text about its changes.
    static std::string Changes(const Release& release);

private:
    void Build(float width);
    // Words from x on, wrapped at width; returns the y below.
    float AddText(const std::vector<Run>& runs, float x, float y, float width, float size, bool medium, u32 color);
    void SetTarget(float y);

    UiFont& Font;
    ReleaseFeed& Feed;

    // The laid out text, from the area's top left corner at no scroll.
    struct Piece
    {
        float X, Y;
        std::string Text;
        float Size;
        FontWeight Weight;
        u32 Color;
    };
    struct Shape
    {
        float X, Y, W, H;
        u32 Color;
        float Radius;
    };
    std::vector<Piece> Pieces;
    std::vector<Shape> Shapes;
    std::vector<float> BlockY; // where each block starts
    float Height = 0;          // of it all
    float Last = 0;
    float PageH = 0; // of the area it is shown in

    // What it was laid out for.
    ReleaseFeed::View Shown;
    float ForWidth = 0, ForScale = 0;
    Language ForLanguage = Language::English;
};

}

#endif

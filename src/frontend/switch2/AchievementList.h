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

#ifndef SWITCH2_ACHIEVEMENTLIST_H
#define SWITCH2_ACHIEVEMENTLIST_H

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "Achievements.h"
#include "UiRender.h"

namespace Switch2
{

class UiFont;

// A game's achievements as a list that scrolls: in the in-game menu
// (GameMenu) and, before the game starts, in the game list (Library). A row
// is as high as its text needs. The page around it is theirs, and so are the
// buttons and the touch (TouchScroll moves Scroll and ScrollTarget).
class AchievementList
{
public:
    explicit AchievementList(UiFont& font) : Font(font) {}
    ~AchievementList() { DropPictures({}); }

    // Where the pictures come from: Achievements::PictureAt. Asked with an
    // Item's Url each frame that its row is on the screen, until it is there.
    using Pictures = std::function<std::shared_ptr<const Badges::Picture>(const std::string&)>;
    void SetPictures(Pictures from) { From = std::move(from); }

    // From the top, or with keep where it is, as far as there are rows.
    void Set(Achievements::List list, bool keep = false);
    const Achievements::List& Get() const { return Ach; }
    // There are some to show.
    bool Usable() const { return Ach.State == Achievements::GameState::Ready && Ach.Count; }
    // Why there are none, by the list's state alone.
    std::string Note() const;
    // "3 of 151 unlocked - 15 of 800 points".
    std::string Summary() const;

    // The space for the rows. Fit breaks the texts for the width, again when
    // it or scale (UiRender::Scale; 0: as before) is another one than before.
    // SetView after it, whose height may go with that of the rows.
    void Fit(float width, float scale = 0);
    void SetView(float height);

    // The rows, headings among them, which cannot be selected.
    struct Row
    {
        const Achievements::Section* Header = nullptr;
        const Achievements::Item* Item = nullptr;
        std::string Points, Side; // on the right; Side: how far it is, or when it was unlocked
        float TextW = 0;          // for the title and the description
        float Y = 0, H = 0;       // within the list
    };
    // The row, or the one below a heading.
    void Select(int row);
    void Move(int by);     // -1 or 1
    void MovePage(int by); // as far as the list shows
    int Selected() const { return Sel; }
    // The row at a height within the view; false when there is none.
    bool SelectAt(float y);

    float Scroll = 0, ScrollTarget = 0;
    float ContentHeight() const { return Rows.empty() ? 0 : Rows.back().Y + Rows.back().H; }
    float MaxScroll() const;

    // With the view's top left corner at x, y. focused: the cursor shows.
    void Render(UiRender& ui, float x, float y, bool focused);

private:
    void Build();
    void KeepVisible();
    // The texture of an item's picture, null while there is none; makes no
    // more than budget new ones.
    const UiTexture* PictureOf(const Achievements::Item& item, int& budget);
    // All but these.
    void DropPictures(const std::set<std::string>& keep);
    static std::string PictureKey(const Achievements::Item& item) { return (item.Unlocked ? "+" : "-") + item.Url; }

    UiFont& Font;
    Achievements::List Ach;
    std::vector<Row> Rows; // point into Ach
    Pictures From;
    std::map<std::string, UiTexture> Textures; // by PictureKey
    int Sel = 0;
    float Width = 0, Scale = 0, View = 0;
    bool Rebuilt = false; // since SetView
};

}

#endif

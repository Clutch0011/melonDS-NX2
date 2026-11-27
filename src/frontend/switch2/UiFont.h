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

#ifndef SWITCH2_UIFONT_H
#define SWITCH2_UIFONT_H

#include <string>
#include <unordered_map>
#include <vector>

#include <switch/types.h>

#include "frontend/glad/glad.h"
#include "third_party/stb_truetype.h"

namespace Switch2
{

class UiRender;

enum class FontWeight : u8
{
    Regular = 0,
    Medium = 1,
};

// UTF-8 text with the built-in Noto Sans faces, and the console's shared
// fonts (pl service) for what they lack: Japanese (and kanji), Korean, and
// the button symbols. The pl session stays open while they are in use (its
// shared memory holds them) and closes at Shutdown. Glyphs are rasterized
// when first drawn, at the surface's pixel size (stb_truetype), into one
// atlas texture. Sizes and positions are in logical pixels (UiRender); a
// size is the em size, as in CSS. One line only: text stops at a newline.
class UiFont
{
public:
    bool Init();
    void Shutdown();

    // Surface pixels per logical pixel (UiRender::Scale); glyphs already
    // rasterized at another scale are dropped.
    void SetScale(float scale);

    float LineHeight(float size) const;
    float Measure(const char* text, float size, FontWeight weight = FontWeight::Regular);

    // Draws text with the top of its line box at y. With maxWidth > 0,
    // text that does not fit is cut with an ellipsis. Returns the width drawn.
    float Draw(UiRender& ui, float x, float y, const char* text, float size, u32 color,
               FontWeight weight = FontWeight::Regular, float maxWidth = 0.f);

    // Draws text wrapped at word boundaries to the width, with the top of
    // the first line at y; a newline starts a new paragraph. Returns the y
    // below the last line.
    float DrawWrapped(UiRender& ui, float x, float y, float width, const char* text, float size, u32 color,
                      FontWeight weight = FontWeight::Regular);

    // Whether every character of the text is in the faces (titles in other
    // scripts fall back to the file name).
    bool CanRender(const char* text) const;

    // Which of the console's shared fonts (Standard, Korean, the button
    // symbols) Init could use, each checked by looking a glyph up: logs the
    // results and returns a one-line summary (About).
    std::string SharedFontSummary() const;

private:
    struct Face
    {
        stbtt_fontinfo Info;
        bool Loaded = false;
    };

    struct Glyph
    {
        int X0 = 0, Y0 = 0, W = 0, H = 0; // bitmap box from the pen on the baseline, pixels
        float U0 = 0, V0 = 0, U1 = 0, V1 = 0;
        float Advance = 0;                // pixels
    };

    int PixelSize(float size) const;
    // The face that has the codepoint, preferring the weight's own; -1 if none.
    int FaceFor(u32 codepoint, FontWeight weight) const;
    const Glyph* GetGlyph(UiRender* ui, int face, u32 codepoint, int pixelSize);
    float Advance(int face, u32 codepoint, int pixelSize);
    void ClearAtlas();

    // Korean text uses a glyph per syllable, at several sizes: 2048 leaves
    // room for the menus' text at 1.5x (TV) without starting over.
    static constexpr int kAtlasSize = 2048;
    // The two built-in weights, then the shared fonts (no weights of their own).
    static constexpr int kBuiltinFaces = 2;
    static constexpr int kFaces = kBuiltinFaces + 3;
    void LoadSharedFonts();

    Face Faces[kFaces];
    float Ascent = 0, Descent = 0, LineGap = 0; // font units, of the regular face
    float EmUnit = 0.001f;                      // 1 / units per em
    float Scale = 1.f;

    GLuint Atlas = 0;
    int ShelfX = 0, ShelfY = 0, ShelfHeight = 0;
    std::unordered_map<u64, Glyph> Glyphs;
    // FaceFor's answers, by codepoint and weight.
    mutable std::unordered_map<u32, s8> FaceCache;
    bool SharedFonts = false; // pl is open (the shared fonts' memory stays mapped)
    std::vector<u8> Scratch;
};

}

#endif

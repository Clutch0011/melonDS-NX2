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

// stb_truetype's declarations first (UiIcons.h includes them too), then its
// implementation, once.
#include "UiIcons.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "UiFont.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <switch.h>

#include "Log.h"
#include "UiRender.h"

extern "C" const unsigned char kNotoSansRegular[];
extern "C" const unsigned long kNotoSansRegularSize;
extern "C" const unsigned char kNotoSansMedium[];
extern "C" const unsigned long kNotoSansMediumSize;

namespace Switch2
{

namespace
{

constexpr u32 kEllipsis = 0x2026;
constexpr u32 kReplacement = '?';

// Decodes one UTF-8 sequence and advances; invalid bytes come out as '?'.
u32 NextCodepoint(const char*& s)
{
    const u8* p = (const u8*)s;
    u32 c = p[0];
    int extra = 0;
    if (c < 0x80) { s += 1; return c; }
    if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; }
    else { s += 1; return kReplacement; }
    for (int i = 1; i <= extra; i++)
    {
        if ((p[i] & 0xC0) != 0x80)
        {
            s += i;
            return kReplacement;
        }
        c = (c << 6) | (p[i] & 0x3F);
    }
    s += extra + 1;
    return c;
}

// A codepoint has 21 bits; the shifts (0 to 3) are above it.
u64 GlyphKey(int face, u32 codepoint, int pixelSize, int shiftX, int shiftY)
{
    return (u64)codepoint | ((u64)shiftX << 24) | ((u64)shiftY << 26) | ((u64)pixelSize << 32) | ((u64)face << 48);
}

// Japanese and Chinese characters: ideographs, kana, CJK punctuation and
// the full-width forms. Their text has no spaces; a line may break between
// any two of them.
bool IsCjk(u32 c)
{
    return (c >= 0x2E80 && c <= 0x30FF) || (c >= 0x3100 && c <= 0x312F) || (c >= 0x31F0 && c <= 0x31FF) ||
           (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

// May not start a line: closing punctuation, small kana, the long vowel
// mark and the like.
bool NoLineStart(u32 c)
{
    static const char32_t kChars[] = U")]},.:;!?%\u2019\u201D\u2026\u2025\u3001\u3002\u3005\u3009\u300B"
                                     U"\u300D\u300F\u3011\u3015\u3017\u3019\u301C\u303B\u3041\u3043\u3045"
                                     U"\u3047\u3049\u3063\u3083\u3085\u3087\u308E\u309B\u309C\u309D\u309E"
                                     U"\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7\u30EE\u30F5"
                                     U"\u30F6\u30FB\u30FC\u30FD\u30FE\uFF01\uFF05\uFF09\uFF0C\uFF0E\uFF1A"
                                     U"\uFF1B\uFF1F\uFF3D\uFF5D\uFF5E\uFF60\uFF61\uFF63\uFF64";
    for (const char32_t* p = kChars; *p; p++)
        if (c == *p)
            return true;
    return false;
}

// May not end a line: opening punctuation.
bool NoLineEnd(u32 c)
{
    static const char32_t kChars[] = U"([{\u2018\u201C\u3008\u300A\u300C\u300E\u3010\u3014\u3016\u3018"
                                     U"\uFF08\uFF3B\uFF5B\uFF5F\uFF62";
    for (const char32_t* p = kChars; *p; p++)
        if (c == *p)
            return true;
    return false;
}

}

bool UiFont::Init()
{
    // The built-in faces; the shared fonts come after them (LoadSharedFonts).
    const unsigned char* data[kBuiltinFaces] = {kNotoSansRegular, kNotoSansMedium};
    for (int i = 0; i < kBuiltinFaces; i++)
    {
        const int offset = stbtt_GetFontOffsetForIndex(data[i], 0);
        Faces[i].Loaded = offset >= 0 && stbtt_InitFont(&Faces[i].Info, data[i], offset);
        if (!Faces[i].Loaded)
            LogPrint("ui: cannot read built-in font %d\n", i);
    }
    if (!Faces[0].Loaded)
        return false;

    int ascent = 0, descent = 0, lineGap = 0;
    stbtt_GetFontVMetrics(&Faces[0].Info, &ascent, &descent, &lineGap);
    Ascent = (float)ascent;
    Descent = (float)descent;
    LineGap = (float)lineGap;
    EmUnit = stbtt_ScaleForMappingEmToPixels(&Faces[0].Info, 1.f);

    glGenTextures(1, &Atlas);
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, Atlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    std::vector<u8> zero(kAtlasSize * kAtlasSize, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kAtlasSize, kAtlasSize, 0, GL_RED, GL_UNSIGNED_BYTE, zero.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
    ClearAtlas();

    LogPrint("ui: Noto Sans regular %lu bytes, medium %lu bytes, atlas %dx%d\n",
             kNotoSansRegularSize, kNotoSansMediumSize, kAtlasSize, kAtlasSize);
    LoadSharedFonts();
    return true;
}

namespace
{
// The shared fonts, in the order they are tried after Noto Sans, with a
// character each has, to check it.
const struct
{
    PlSharedFontType Type;
    const char* Name;
    u32 Probe;
} kShared[] = {
    {PlSharedFontType_Standard, "standard", 'A'},
    {PlSharedFontType_ChineseSimplified, "chinese", 0x4EEC},   // CJK "men", simplified only
    {PlSharedFontType_ExtChineseSimplified, "chinese ext", 0}, // rarer characters: nothing to probe
    {PlSharedFontType_KO, "korean", 0xAC00},                   // HANGUL SYLLABLE GA
    {PlSharedFontType_NintendoExt, "symbols", 0xE0E0},         // the A button
};
// The Chinese faces, tried first for CJK when the interface is Chinese.
constexpr int kChineseShared = 1, kChineseExtShared = 2;
}

void UiFont::LoadSharedFonts()
{
    static_assert(sizeof(kShared) / sizeof(kShared[0]) == kFaces - kBuiltinFaces, "a face per shared font");
    const Result rc = plInitialize(PlServiceType_User);
    if (R_FAILED(rc))
    {
        LogPrint("ui: no shared fonts (plInitialize 0x%x): Latin text only\n", rc);
        return;
    }
    SharedFonts = true;

    for (int i = 0; i < kFaces - kBuiltinFaces; i++)
    {
        Face& face = Faces[kBuiltinFaces + i];
        PlFontData font = {};
        const Result frc = plGetSharedFontByType(&font, kShared[i].Type);
        LogPrint("ui: shared %s font: 0x%x, %u bytes at %p\n", kShared[i].Name, frc, font.size, font.address);
        if (R_SUCCEEDED(frc) && font.address && font.size)
        {
            const u8* data = (const u8*)font.address;
            const int offset = stbtt_GetFontOffsetForIndex(data, 0);
            face.Loaded = offset >= 0 && stbtt_InitFont(&face.Info, data, offset);
        }
        if (!face.Loaded)
            LogPrint("ui: shared %s font not usable\n", kShared[i].Name);
    }
}

std::string UiFont::SharedFontSummary() const
{
    if (!SharedFonts)
        return "not available";
    std::string summary;
    for (int i = 0; i < kFaces - kBuiltinFaces; i++)
    {
        const Face& face = Faces[kBuiltinFaces + i];
        if (!kShared[i].Probe)
        {
            LogPrint("font: shared %s font %s\n", kShared[i].Name, face.Loaded ? "loaded" : "NOT loaded");
            summary += std::string(summary.empty() ? "" : ", ") + kShared[i].Name + (face.Loaded ? " ok" : " no");
            continue;
        }
        const int glyph = face.Loaded ? stbtt_FindGlyphIndex(&face.Info, (int)kShared[i].Probe) : 0;
        LogPrint("font: shared %s font %s, glyph U+%04X %s (index %d)\n", kShared[i].Name,
                 face.Loaded ? "loaded" : "NOT loaded", kShared[i].Probe, glyph ? "readable" : "NOT readable", glyph);
        summary += std::string(summary.empty() ? "" : ", ") + kShared[i].Name + (glyph ? " ok" : " no");
    }
    return summary;
}

void UiFont::Shutdown()
{
    // Each step logged: see the shutdown in main.cpp.
    LogPrint("exit: fonts: atlas and glyphs\n");
    if (Atlas)
        glDeleteTextures(1, &Atlas);
    Atlas = 0;
    Glyphs.clear();
    FaceCache.clear();
    for (int i = kBuiltinFaces; i < kFaces; i++)
        Faces[i].Loaded = false;
    LogPrint("exit: fonts: plExit\n");
    if (SharedFonts)
        plExit();
    SharedFonts = false;
}

void UiFont::SetLanguage(Language language)
{
    CutLogged.clear(); // log the new language's cuts too
    const bool chinese = language == Language::Chinese;
    if (chinese == PreferChinese)
        return;
    PreferChinese = chinese;
    FaceCache.clear(); // the glyphs stay: they are kept by face
}

void UiFont::SetScale(float scale)
{
    if (scale == Scale)
        return;
    Scale = scale;
    ClearAtlas();
}

void UiFont::ClearAtlas()
{
    Glyphs.clear();
    ShelfX = ShelfY = 1;
    ShelfHeight = 0;
}

int UiFont::PixelSize(float size) const
{
    return (int)lroundf(size * Scale);
}

float UiFont::LineHeight(float size) const
{
    return (Ascent - Descent + LineGap) * EmUnit * size;
}

int UiFont::FaceFor(u32 codepoint, FontWeight weight) const
{
    if (UiIcons::Has(codepoint))
        return kIconFace;
    const u32 key = (codepoint << 1) | (u32)weight;
    const auto it = FaceCache.find(key);
    if (it != FaceCache.end())
        return it->second;

    int found = -1;
    if (PreferChinese && IsCjk(codepoint))
        for (int shared : {kChineseShared, kChineseExtShared})
        {
            const Face& face = Faces[kBuiltinFaces + shared];
            if (found < 0 && face.Loaded && stbtt_FindGlyphIndex(&face.Info, (int)codepoint))
                found = kBuiltinFaces + shared;
        }
    const int preferred = (int)weight;
    if (found < 0 && Faces[preferred].Loaded && stbtt_FindGlyphIndex(&Faces[preferred].Info, (int)codepoint))
        found = preferred;
    for (int i = 0; i < kFaces && found < 0; i++)
        if (i != preferred && Faces[i].Loaded && stbtt_FindGlyphIndex(&Faces[i].Info, (int)codepoint))
            found = i;
    FaceCache.emplace(key, (s8)found);
    return found;
}

float UiFont::Advance(int face, u32 codepoint, int pixelSize)
{
    if (face == kIconFace)
        return UiIcons::Measure(codepoint, pixelSize).Advance;
    const stbtt_fontinfo& info = Faces[face].Info;
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)pixelSize);
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&info, (int)codepoint, &advance, &bearing);
    return advance * scale;
}

const UiFont::Glyph* UiFont::GetGlyph(UiRender* ui, int face, u32 codepoint, int pixelSize, int shiftX, int shiftY)
{
    const u64 key = GlyphKey(face, codepoint, pixelSize, shiftX, shiftY);
    auto it = Glyphs.find(key);
    if (it != Glyphs.end())
        return &it->second;

    const bool icon = face == kIconFace;
    const stbtt_fontinfo& info = icon ? Faces[0].Info : Faces[face].Info;
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)pixelSize);
    const int index = icon ? 0 : stbtt_FindGlyphIndex(&info, (int)codepoint);
    const float moveX = shiftX * 0.25f, moveY = shiftY * 0.25f;

    Glyph g;
    if (icon)
    {
        const UiIcons::Box box = UiIcons::Measure(codepoint, pixelSize, moveX, moveY);
        g.Advance = box.Advance;
        g.X0 = box.X0;
        g.Y0 = box.Y0;
        g.W = box.W;
        g.H = box.H;
    }
    else
    {
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&info, index, &advance, &bearing);
        g.Advance = advance * scale;

        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetGlyphBitmapBoxSubpixel(&info, index, scale, scale, moveX, moveY, &x0, &y0, &x1, &y1);
        g.X0 = x0;
        g.Y0 = y0;
        g.W = x1 - x0;
        g.H = y1 - y0;
    }

    if (g.W > 0 && g.H > 0)
    {
        if (g.W + 2 > kAtlasSize || g.H + 2 > kAtlasSize)
            return nullptr;

        if (ShelfX + g.W + 1 > kAtlasSize)
        {
            ShelfX = 1;
            ShelfY += ShelfHeight + 1;
            ShelfHeight = 0;
        }
        if (ShelfY + g.H + 1 > kAtlasSize)
        {
            // Full: start over. What is batched still points at the old
            // glyphs, so draw it first.
            if (ui)
                ui->Flush();
            ClearAtlas();
        }

        Scratch.assign((size_t)g.W * g.H, 0);
        if (icon)
            UiIcons::Render(codepoint, pixelSize, Scratch.data(), moveX, moveY);
        else
            stbtt_MakeGlyphBitmapSubpixel(&info, Scratch.data(), g.W, g.H, g.W, scale, scale, moveX, moveY, index);

        GLint previous = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        glBindTexture(GL_TEXTURE_2D, Atlas);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, ShelfX, ShelfY, g.W, g.H, GL_RED, GL_UNSIGNED_BYTE, Scratch.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glBindTexture(GL_TEXTURE_2D, (GLuint)previous);

        g.U0 = (float)ShelfX / kAtlasSize;
        g.V0 = (float)ShelfY / kAtlasSize;
        g.U1 = (float)(ShelfX + g.W) / kAtlasSize;
        g.V1 = (float)(ShelfY + g.H) / kAtlasSize;

        ShelfX += g.W + 1;
        ShelfHeight = std::max(ShelfHeight, g.H);
    }

    return &Glyphs.emplace(key, g).first->second;
}

float UiFont::Measure(const char* text, float size, FontWeight weight)
{
    const int px = PixelSize(size);
    float width = 0;
    for (const char* s = text; *s && *s != '\n';)
    {
        u32 c = NextCodepoint(s);
        int face = FaceFor(c, weight);
        if (face < 0)
        {
            c = kReplacement;
            face = (int)weight;
        }
        width += Advance(face, c, px);
    }
    return width / Scale;
}

float UiFont::ColumnAfter(std::initializer_list<const char*> labels, float size, float minimum, float gap)
{
    float column = minimum;
    for (const char* label : labels)
        column = std::max(column, Measure(label, size) + gap);
    return column;
}

float UiFont::DrawWrapped(UiRender& ui, float x, float y, float width, const char* text, float size, u32 color,
                          FontWeight weight, const Marks* marks)
{
    return Wrap(&ui, x, y, width, text, size, color, weight, marks);
}

float UiFont::WrappedHeight(float width, const char* text, float size, FontWeight weight, const Marks* marks)
{
    return Wrap(nullptr, 0, 0, width, text, size, 0, weight, marks);
}

std::vector<std::string> UiFont::WrappedLines(float width, const char* text, float size, FontWeight weight, bool* whole)
{
    std::vector<std::string> lines;
    *whole = true;
    Wrap(nullptr, 0, 0, width, text, size, 0, weight, nullptr, &lines, whole);
    return lines;
}

float UiFont::Wrap(UiRender* ui, float x, float y, float width, const char* text, float size, u32 color,
                   FontWeight weight, const Marks* marks, std::vector<std::string>* lines, bool* whole)
{
    // Greedy, piece by piece: a piece is a word, or a CJK character with the
    // punctuation that must stay with it. A paragraph break leaves half a
    // line free. Widths add up (no kerning), so each piece is measured once.
    const float lineH = LineHeight(size) * 1.15f;
    const float spaceW = Measure(" ", size, weight);
    std::string line, piece;
    // The mark of each byte of the two: 0, '[' or '{'.
    std::string lineMarks, pieceMarks;
    char mark = 0;
    float lineW = 0;
    bool spaceBefore = false;   // the piece being built follows a space
    bool lineHasPiece = false;

    auto newLine = [&]() {
        // The line fits; the slack keeps rounding from cutting it.
        if (ui)
            DrawLine(*ui, x, y, line.c_str(), size, color, weight, width + 0.5f, marks, lineMarks.c_str());
        if (lines)
            lines->push_back(line);
        y += lineH;
        line.clear();
        lineMarks.clear();
        lineW = 0;
        lineHasPiece = false;
    };
    // Puts the piece on the line, or on a new one; a piece wider than a
    // whole line is broken where it must be.
    auto flushPiece = [&]() {
        if (piece.empty())
            return;
        const float pieceW = Measure(piece.c_str(), size, weight);
        const float gap = lineHasPiece && spaceBefore ? spaceW : 0;
        if (lineHasPiece && lineW + gap + pieceW > width)
            newLine();
        else if (lineHasPiece && spaceBefore)
        {
            line += ' ';
            lineMarks += lineMarks.back();
            lineW += spaceW;
        }
        if (lineW + pieceW > width)
        {
            if (whole)
                *whole = false;
            for (const char* s = piece.c_str(); *s;)
            {
                const char* start = s;
                NextCodepoint(s);
                const std::string ch(start, s);
                const float w = Measure(ch.c_str(), size, weight);
                if (lineHasPiece && lineW + w > width)
                    newLine();
                line += ch;
                lineMarks.append(pieceMarks, start - piece.c_str(), ch.size());
                lineW += w;
                lineHasPiece = true;
            }
        }
        else
        {
            line += piece;
            lineMarks += pieceMarks;
            lineW += pieceW;
            lineHasPiece = true;
        }
        piece.clear();
        pieceMarks.clear();
        spaceBefore = false;
    };

    bool breakAfter = false; // a break may follow the piece's last character
    for (const char* s = text;;)
    {
        if (!*s || *s == '\n')
        {
            flushPiece();
            if (lineHasPiece)
                newLine();
            if (!*s)
                break;
            y += lineH * 0.5f; // a new paragraph
            s++;
            spaceBefore = breakAfter = false;
            continue;
        }
        if (*s == ' ')
        {
            flushPiece();
            spaceBefore = lineHasPiece;
            breakAfter = false;
            s++;
            continue;
        }
        if (marks && strchr("[]{}", *s))
        {
            mark = *s == '[' || *s == '{' ? *s : 0;
            s++;
            continue;
        }
        const char* start = s;
        const u32 c = NextCodepoint(s);
        const bool cjk = IsCjk(c);
        // A break before this character: after a CJK character, or before
        // one, unless punctuation holds the two together.
        if (!piece.empty() && (breakAfter || cjk) && !NoLineStart(c))
        {
            const char* last = piece.c_str();
            u32 prev = 0;
            while (*last)
                prev = NextCodepoint(last);
            if (!NoLineEnd(prev))
                flushPiece();
        }
        piece.append(start, s);
        pieceMarks.append(s - start, mark);
        breakAfter = cjk && !NoLineEnd(c);
    }
    return y;
}

float UiFont::Draw(UiRender& ui, float x, float y, const char* text, float size, u32 color,
                   FontWeight weight, float maxWidth)
{
    return DrawLine(ui, x, y, text, size, color, weight, maxWidth, nullptr, nullptr);
}

float UiFont::DrawLine(UiRender& ui, float x, float y, const char* text, float size, u32 color,
                       FontWeight weight, float maxWidth, const Marks* marks, const char* byteMarks)
{
    const int px = PixelSize(size);
    if (px <= 0 || !text)
        return 0;

    // Room for the text before the ellipsis when it does not fit.
    float limit = 0;
    if (maxWidth > 0 && Measure(text, size, weight) > maxWidth)
    {
        if (CutLogged.size() < 500 && CutLogged.insert(text).second)
            LogPrint("ui: cut to %.0f of %.0f px (%s): \"%s\"\n", maxWidth, Measure(text, size, weight),
                     LanguageName(UiLanguage()), text);
        const int ellipsisFace = std::max(0, FaceFor(kEllipsis, weight));
        limit = maxWidth * Scale - Advance(ellipsisFace, kEllipsis, px);
    }

    const stbtt_fontinfo& reference = Faces[(int)weight].Loaded ? Faces[(int)weight].Info : Faces[0].Info;
    const float scale = stbtt_ScaleForMappingEmToPixels(&reference, (float)px);
    const float baseline = roundf(y * Scale + Ascent * scale);
    const float startX = roundf(x * Scale);
    float pen = startX;
    u32 ink = color;

    auto put = [&](int face, u32 c) {
        const Glyph* g = GetGlyph(&ui, face, c, px);
        if (!g)
            return;
        if (g->W > 0)
        {
            const float gx = roundf(pen) + g->X0;
            const float gy = baseline + g->Y0;
            ui.Glyph(Atlas, gx / Scale, gy / Scale, g->W / Scale, g->H / Scale, g->U0, g->V0, g->U1, g->V1, ink);
        }
        pen += g->Advance;
    };

    for (const char* s = text; *s && *s != '\n';)
    {
        if (marks)
        {
            const char m = byteMarks[s - text];
            ink = m == '[' ? marks->Square : m == '{' ? marks->Curly : color;
        }
        u32 c = NextCodepoint(s);
        int face = FaceFor(c, weight);
        if (face < 0)
        {
            c = kReplacement;
            face = (int)weight;
        }
        if (limit > 0 && pen - startX + Advance(face, c, px) > limit)
        {
            put(std::max(0, FaceFor(kEllipsis, weight)), kEllipsis);
            break;
        }
        put(face, c);
    }
    return (pen - startX) / Scale;
}

void UiFont::DrawCentered(UiRender& ui, float x, float y, u32 codepoint, float size, u32 color, FontWeight weight)
{
    const int px = PixelSize(size);
    const int face = FaceFor(codepoint, weight);
    if (px <= 0 || face < 0)
        return;

    // The middle from the pen on the baseline, in pixels (y down).
    float midX = UiIcons::kMiddleX * px, midY = UiIcons::kMiddleY * px;
    if (face != kIconFace)
    {
        const stbtt_fontinfo& info = Faces[face].Info;
        const float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)px);
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!stbtt_GetCodepointBox(&info, (int)codepoint, &x0, &y0, &x1, &y1))
            return;
        midX = (x0 + x1) * 0.5f * scale;
        midY = -(y0 + y1) * 0.5f * scale;
    }

    // The pen, in quarters of a pixel: whole pixels and what is left.
    const int penX = (int)lroundf((x * Scale - midX) * 4), penY = (int)lroundf((y * Scale - midY) * 4);
    const Glyph* g = GetGlyph(&ui, face, codepoint, px, penX & 3, penY & 3);
    if (g && g->W > 0)
        ui.Glyph(Atlas, ((penX >> 2) + g->X0) / Scale, ((penY >> 2) + g->Y0) / Scale, g->W / Scale, g->H / Scale,
                 g->U0, g->V0, g->U1, g->V1, color);
}

bool UiFont::CanRender(const char* text) const
{
    for (const char* s = text; *s && *s != '\n';)
    {
        const u32 c = NextCodepoint(s);
        if (c < 0x20)
            continue;
        if (FaceFor(c, FontWeight::Regular) < 0)
            return false;
    }
    return true;
}

}

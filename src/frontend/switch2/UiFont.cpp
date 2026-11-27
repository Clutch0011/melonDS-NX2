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

u64 GlyphKey(int face, u32 codepoint, int pixelSize)
{
    return (u64)codepoint | ((u64)pixelSize << 32) | ((u64)face << 48);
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
    {PlSharedFontType_KO, "korean", 0xAC00},          // HANGUL SYLLABLE GA
    {PlSharedFontType_NintendoExt, "symbols", 0xE0E0}, // the A button
};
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
        const int glyph = face.Loaded ? stbtt_FindGlyphIndex(&face.Info, (int)kShared[i].Probe) : 0;
        LogPrint("font: shared %s font %s, glyph U+%04X %s (index %d)\n", kShared[i].Name,
                 face.Loaded ? "loaded" : "NOT loaded", kShared[i].Probe, glyph ? "readable" : "NOT readable", glyph);
        summary += std::string(summary.empty() ? "" : ", ") + kShared[i].Name + (glyph ? " ok" : " no");
    }
    return summary;
}

void UiFont::Shutdown()
{
    if (Atlas)
        glDeleteTextures(1, &Atlas);
    Atlas = 0;
    Glyphs.clear();
    FaceCache.clear();
    for (int i = kBuiltinFaces; i < kFaces; i++)
        Faces[i].Loaded = false;
    if (SharedFonts)
        plExit();
    SharedFonts = false;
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
    const u32 key = (codepoint << 1) | (u32)weight;
    const auto it = FaceCache.find(key);
    if (it != FaceCache.end())
        return it->second;

    int found = -1;
    const int preferred = (int)weight;
    if (Faces[preferred].Loaded && stbtt_FindGlyphIndex(&Faces[preferred].Info, (int)codepoint))
        found = preferred;
    for (int i = 0; i < kFaces && found < 0; i++)
        if (i != preferred && Faces[i].Loaded && stbtt_FindGlyphIndex(&Faces[i].Info, (int)codepoint))
            found = i;
    FaceCache.emplace(key, (s8)found);
    return found;
}

float UiFont::Advance(int face, u32 codepoint, int pixelSize)
{
    const stbtt_fontinfo& info = Faces[face].Info;
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)pixelSize);
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&info, (int)codepoint, &advance, &bearing);
    return advance * scale;
}

const UiFont::Glyph* UiFont::GetGlyph(UiRender* ui, int face, u32 codepoint, int pixelSize)
{
    const u64 key = GlyphKey(face, codepoint, pixelSize);
    auto it = Glyphs.find(key);
    if (it != Glyphs.end())
        return &it->second;

    const stbtt_fontinfo& info = Faces[face].Info;
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)pixelSize);
    const int index = stbtt_FindGlyphIndex(&info, (int)codepoint);

    Glyph g;
    int advance = 0, bearing = 0;
    stbtt_GetGlyphHMetrics(&info, index, &advance, &bearing);
    g.Advance = advance * scale;

    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(&info, index, scale, scale, &x0, &y0, &x1, &y1);
    g.X0 = x0;
    g.Y0 = y0;
    g.W = x1 - x0;
    g.H = y1 - y0;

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
        stbtt_MakeGlyphBitmap(&info, Scratch.data(), g.W, g.H, g.W, scale, scale, index);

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

float UiFont::DrawWrapped(UiRender& ui, float x, float y, float width, const char* text, float size, u32 color,
                          FontWeight weight)
{
    // Greedy, word by word; a paragraph break leaves half a line free.
    const float lineH = LineHeight(size) * 1.15f;
    std::string line;
    for (const char* p = text; ; )
    {
        const char* end = p;
        while (*end && *end != ' ' && *end != '\n')
            end++;
        const std::string word(p, end);
        const std::string trial = line.empty() ? word : line + " " + word;
        if (!line.empty() && Measure(trial.c_str(), size, weight) > width)
        {
            Draw(ui, x, y, line.c_str(), size, color, weight);
            y += lineH;
            line = word;
        }
        else
        {
            line = trial;
        }
        if (*end == ' ')
        {
            p = end + 1;
            continue;
        }
        if (!line.empty())
        {
            Draw(ui, x, y, line.c_str(), size, color, weight, width);
            y += lineH;
            line.clear();
        }
        if (!*end)
            break;
        y += lineH * 0.5f; // a new paragraph
        p = end + 1;
    }
    return y;
}

float UiFont::Draw(UiRender& ui, float x, float y, const char* text, float size, u32 color,
                   FontWeight weight, float maxWidth)
{
    const int px = PixelSize(size);
    if (px <= 0 || !text)
        return 0;

    // Room for the text before the ellipsis when it does not fit.
    float limit = 0;
    if (maxWidth > 0 && Measure(text, size, weight) > maxWidth)
    {
        const int ellipsisFace = std::max(0, FaceFor(kEllipsis, weight));
        limit = maxWidth * Scale - Advance(ellipsisFace, kEllipsis, px);
    }

    const stbtt_fontinfo& reference = Faces[(int)weight].Loaded ? Faces[(int)weight].Info : Faces[0].Info;
    const float scale = stbtt_ScaleForMappingEmToPixels(&reference, (float)px);
    const float baseline = roundf(y * Scale + Ascent * scale);
    const float startX = roundf(x * Scale);
    float pen = startX;

    auto put = [&](int face, u32 c) {
        const Glyph* g = GetGlyph(&ui, face, c, px);
        if (!g)
            return;
        if (g->W > 0)
        {
            const float gx = roundf(pen) + g->X0;
            const float gy = baseline + g->Y0;
            ui.Glyph(Atlas, gx / Scale, gy / Scale, g->W / Scale, g->H / Scale, g->U0, g->V0, g->U1, g->V1, color);
        }
        pen += g->Advance;
    };

    for (const char* s = text; *s && *s != '\n';)
    {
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

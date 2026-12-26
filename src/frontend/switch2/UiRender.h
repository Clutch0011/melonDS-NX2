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

#ifndef SWITCH2_UIRENDER_H
#define SWITCH2_UIRENDER_H

#include <vector>

#include <switch/types.h>

#include "frontend/glad/glad.h"
#include "View.h"

namespace Switch2
{

struct UiTexture
{
    GLuint Id = 0;
    int Width = 0, Height = 0;
};

// Draws the frontend screens with OpenGL, batched: rounded rectangles (a
// distance field, so the edges stay smooth), outlines, images and text
// glyphs. Coordinates are logical pixels of a 1280x720 screen, scaled to
// the surface (1x at 720p, 1.5x at 1080p); of a 720x1280 one when drawn for
// the Switch held in portrait (Begin's turn).
class UiRender
{
public:
    static constexpr float kWidth = 1280.f;
    static constexpr float kHeight = 720.f;

    bool Init();
    void Shutdown();

    // A frame on a surface of this size, in pixels, turned as View::Turn.
    // Draw calls in between are batched; End draws what is left.
    void Begin(int surfaceWidth, int surfaceHeight, int turn = 0);
    void End();

    // The size of the screen drawn on now, in logical pixels: kWidth x
    // kHeight, or the other way round in portrait.
    float Width() const { return Screen.Tall() ? kHeight : kWidth; }
    float Height() const { return Screen.Tall() ? kWidth : kHeight; }

    // Surface pixels per logical pixel.
    float Scale() const { return PixelScale; }

    // The melon logo (UiImages.c), 96x96: draw it at up to 64 logical
    // pixels (96 surface pixels at 1080p). Id 0 if it could not be made.
    const UiTexture& Logo() const { return LogoTexture; }

    void Rect(float x, float y, float w, float h, u32 color, float radius = 0.f);
    void Outline(float x, float y, float w, float h, u32 color, float radius, float thickness);
    void Image(const UiTexture& texture, float x, float y, float w, float h, u32 tint = 0xFFFFFFFF);
    // One of a texture's square pictures, which are one below the other.
    void Picture(const UiTexture& texture, int index, float x, float y, float size);
    // An alpha-only glyph of the font atlas, tinted (UiFont).
    void Glyph(GLuint atlas, float x, float y, float w, float h,
               float u0, float v0, float u1, float v1, u32 color);

    // What is drawn next is turned about a point, in quarter turns
    // clockwise, until it is set back to 0 (text that stands sideways).
    void SetTurn(int turns, float x = 0.f, float y = 0.f);

    // Images drawn next turn the colors under them into their opposites, as
    // far as they are white, until it is set back to false.
    void SetInvert(bool on);

    // Drawing outside the rectangle is cut away until the matching PopClip.
    void PushClip(float x, float y, float w, float h);
    void PopClip();

    // Draws the batch now (before a texture it uses changes).
    void Flush();

    // RGBA8 textures, pixels in R, G, B, A byte order. Nearest filtering
    // keeps pixel art (ROM icons) sharp when scaled by whole steps.
    static UiTexture CreateTexture(int width, int height, const u8* rgba, bool nearest);
    static void DeleteTexture(UiTexture& texture);

private:
    struct Vertex
    {
        float X, Y;          // pixels of the view
        float U, V;
        u32 Color;           // R, G, B, A bytes
        float LocalX, LocalY; // from the rectangle's centre, pixels
        float HalfW, HalfH;
        float Radius, Border, Mode;
    };

    enum Mode { ModeShape = 0, ModeImage = 1, ModeGlyph = 2 };

    void Quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1,
              u32 color, float radius, float border, Mode mode, float pad);
    void UseTexture(GLuint texture);
    void ApplyClip();

    GLuint Program = 0;
    GLint ScreenLoc = -1, TurnLoc = -1;
    GLuint VertexArray = 0, VertexBuffer = 0;
    GLuint WhiteTexture = 0;
    static constexpr int kLogoSize = 96;
    UiTexture LogoTexture;
    GLuint BoundTexture = 0;

    View Screen;
    float PixelScale = 1.f;
    int DrawTurn = 0;                 // SetTurn
    float TurnX = 0.f, TurnY = 0.f;   // whole pixels, to keep glyphs sharp

    std::vector<Vertex> Batch;

    struct ClipRect { int X, Y, W, H; };
    std::vector<ClipRect> Clips;
};

}

#endif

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

#include "UiRender.h"

#include <algorithm>
#include <math.h>
#include <stddef.h>

#include "Log.h"

extern "C" const unsigned char kLogoRGBA[];
extern "C" const unsigned long kLogoRGBASize;

namespace Switch2
{

namespace
{

const char* kVertexShader = R"(#version 330 core
uniform vec2 uScreen;
uniform mat2 uTurn; // View::Matrix

layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aTexcoord;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aLocal;
layout(location = 4) in vec2 aHalf;
layout(location = 5) in vec3 aParams;

out vec2 vTexcoord;
out vec4 vColor;
out vec2 vLocal;
flat out vec2 vHalf;
flat out vec3 vParams;

void main()
{
    vec2 ndc = aPosition / uScreen * 2.0 - 1.0;
    gl_Position = vec4(uTurn * vec2(ndc.x, -ndc.y), 0.0, 1.0);
    vTexcoord = aTexcoord;
    vColor = aColor;
    vLocal = aLocal;
    vHalf = aHalf;
    vParams = aParams;
}
)";

// Shapes: coverage of a rounded box from its signed distance, one pixel of
// antialiasing; with a border, the inside past the border is cut out.
const char* kFragmentShader = R"(#version 330 core
uniform sampler2D uTexture;

in vec2 vTexcoord;
in vec4 vColor;
in vec2 vLocal;
flat in vec2 vHalf;
flat in vec3 vParams; // radius, border, mode

out vec4 oColor;

float RoundBox(vec2 p, vec2 halfSize, float radius)
{
    vec2 q = abs(p) - halfSize + radius;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

void main()
{
    if (vParams.z < 0.5)
    {
        float d = RoundBox(vLocal, vHalf, vParams.x);
        float a = clamp(0.5 - d, 0.0, 1.0);
        if (vParams.y > 0.0)
            a *= clamp(0.5 + d + vParams.y, 0.0, 1.0);
        oColor = vec4(vColor.rgb, vColor.a * a);
    }
    else if (vParams.z < 1.5)
    {
        oColor = texture(uTexture, vTexcoord) * vColor;
    }
    else
    {
        oColor = vec4(vColor.rgb, vColor.a * texture(uTexture, vTexcoord).r);
    }
}
)";

GLuint Compile(GLenum type, const char* source)
{
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        LogPrint("ui: shader failed to compile:\n%s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

// 0xAARRGGBB to R, G, B, A bytes in memory order.
u32 ToVertexColor(u32 argb)
{
    const u32 a = argb >> 24, r = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, b = argb & 0xFF;
    return r | (g << 8) | (b << 16) | (a << 24);
}

}

bool UiRender::Init()
{
    GLuint vs = Compile(GL_VERTEX_SHADER, kVertexShader);
    GLuint fs = Compile(GL_FRAGMENT_SHADER, kFragmentShader);
    if (!vs || !fs)
        return false;

    Program = glCreateProgram();
    glAttachShader(Program, vs);
    glAttachShader(Program, fs);
    glLinkProgram(Program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(Program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        LogPrint("ui: shader program failed to link\n");
        return false;
    }
    glUseProgram(Program);
    glUniform1i(glGetUniformLocation(Program, "uTexture"), 0);
    ScreenLoc = glGetUniformLocation(Program, "uScreen");
    TurnLoc = glGetUniformLocation(Program, "uTurn");

    glGenVertexArrays(1, &VertexArray);
    glBindVertexArray(VertexArray);
    glGenBuffers(1, &VertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, VertexBuffer);
    const GLsizei stride = sizeof(Vertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, (void*)offsetof(Vertex, X));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void*)offsetof(Vertex, U));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void*)offsetof(Vertex, Color));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, (void*)offsetof(Vertex, LocalX));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, stride, (void*)offsetof(Vertex, HalfW));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, stride, (void*)offsetof(Vertex, Radius));
    glBindVertexArray(0);

    const u8 white[4] = {255, 255, 255, 255};
    WhiteTexture = CreateTexture(1, 1, white, true).Id;
    if (kLogoRGBASize == (unsigned long)kLogoSize * kLogoSize * 4)
        LogoTexture = CreateTexture(kLogoSize, kLogoSize, kLogoRGBA, false);

    Batch.reserve(6 * 1024);
    return glGetError() == GL_NO_ERROR;
}

void UiRender::Shutdown()
{
    if (VertexBuffer) glDeleteBuffers(1, &VertexBuffer);
    if (VertexArray) glDeleteVertexArrays(1, &VertexArray);
    if (WhiteTexture) glDeleteTextures(1, &WhiteTexture);
    DeleteTexture(LogoTexture);
    if (Program) glDeleteProgram(Program);
    VertexBuffer = VertexArray = WhiteTexture = Program = 0;
}

void UiRender::Begin(int surfaceWidth, int surfaceHeight, int turn)
{
    Screen = {turn, surfaceWidth, surfaceHeight};
    PixelScale = std::min(surfaceWidth / kWidth, surfaceHeight / kHeight);

    glViewport(0, 0, surfaceWidth, surfaceHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(Program);
    glUniform2f(ScreenLoc, (float)Screen.Width(), (float)Screen.Height());
    glUniformMatrix2fv(TurnLoc, 1, GL_FALSE, Screen.Matrix());
    glBindVertexArray(VertexArray);
    glBindBuffer(GL_ARRAY_BUFFER, VertexBuffer);
    glActiveTexture(GL_TEXTURE0);
    BoundTexture = WhiteTexture;
    glBindTexture(GL_TEXTURE_2D, BoundTexture);

    Batch.clear();
    Clips.clear();
}

void UiRender::End()
{
    Flush();
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void UiRender::Flush()
{
    if (Batch.empty())
        return;
    glBufferData(GL_ARRAY_BUFFER, Batch.size() * sizeof(Vertex), Batch.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)Batch.size());
    Batch.clear();
}

void UiRender::UseTexture(GLuint texture)
{
    if (texture == BoundTexture)
        return;
    Flush();
    BoundTexture = texture;
    glBindTexture(GL_TEXTURE_2D, texture);
}

// pad: pixels added around a shape so that its antialiased edge is drawn.
void UiRender::Quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                    u32 color, float radius, float border, Mode mode, float pad)
{
    const float s = PixelScale;
    const float px = x * s - pad, py = y * s - pad;
    const float pw = w * s + 2 * pad, ph = h * s + 2 * pad;
    const float halfW = w * s * 0.5f, halfH = h * s * 0.5f;
    const float r = std::min(radius * s, std::min(halfW, halfH));
    const float b = border * s;
    const u32 c = ToVertexColor(color);

    auto vertex = [&](float fx, float fy) {
        Vertex v;
        v.X = px + fx * pw;
        v.Y = py + fy * ph;
        v.U = u0 + (u1 - u0) * fx;
        v.V = v0 + (v1 - v0) * fy;
        v.Color = c;
        v.LocalX = v.X - (px + pw * 0.5f);
        v.LocalY = v.Y - (py + ph * 0.5f);
        const float dx = v.X - TurnX, dy = v.Y - TurnY;
        switch (DrawTurn)
        {
        case 1: v.X = TurnX - dy; v.Y = TurnY + dx; break;
        case 2: v.X = TurnX - dx; v.Y = TurnY - dy; break;
        case 3: v.X = TurnX + dy; v.Y = TurnY - dx; break;
        default: break;
        }
        v.HalfW = halfW;
        v.HalfH = halfH;
        v.Radius = r;
        v.Border = b;
        v.Mode = (float)mode;
        return v;
    };
    const Vertex tl = vertex(0, 0), tr = vertex(1, 0), bl = vertex(0, 1), br = vertex(1, 1);
    Batch.push_back(tl);
    Batch.push_back(bl);
    Batch.push_back(br);
    Batch.push_back(tl);
    Batch.push_back(br);
    Batch.push_back(tr);
}

void UiRender::Rect(float x, float y, float w, float h, u32 color, float radius)
{
    if (w <= 0 || h <= 0 || (color >> 24) == 0)
        return;
    Quad(x, y, w, h, 0, 0, 0, 0, color, radius, 0.f, ModeShape, 1.f);
}

void UiRender::Outline(float x, float y, float w, float h, u32 color, float radius, float thickness)
{
    if (w <= 0 || h <= 0 || (color >> 24) == 0)
        return;
    Quad(x, y, w, h, 0, 0, 0, 0, color, radius, thickness, ModeShape, 1.f);
}

void UiRender::Image(const UiTexture& texture, float x, float y, float w, float h, u32 tint)
{
    if (!texture.Id)
        return;
    UseTexture(texture.Id);
    Quad(x, y, w, h, 0, 0, 1, 1, tint, 0.f, 0.f, ModeImage, 0.f);
}

void UiRender::Picture(const UiTexture& texture, int index, float x, float y, float size)
{
    if (!texture.Id)
        return;
    UseTexture(texture.Id);
    const float step = (float)texture.Width / texture.Height;
    Quad(x, y, size, size, 0, index * step, 1, (index + 1) * step, 0xFFFFFFFF, 0.f, 0.f, ModeImage, 0.f);
}

void UiRender::Glyph(GLuint atlas, float x, float y, float w, float h,
                     float u0, float v0, float u1, float v1, u32 color)
{
    UseTexture(atlas);
    Quad(x, y, w, h, u0, v0, u1, v1, color, 0.f, 0.f, ModeGlyph, 0.f);
}

void UiRender::SetTurn(int turns, float x, float y)
{
    DrawTurn = turns & 3;
    TurnX = roundf(x * PixelScale);
    TurnY = roundf(y * PixelScale);
}

void UiRender::SetInvert(bool on)
{
    Flush();
    if (on)
        glBlendFuncSeparate(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_ZERO, GL_ONE);
    else
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void UiRender::PushClip(float x, float y, float w, float h)
{
    Flush();
    const float s = PixelScale;
    int cx = (int)(x * s), cy = (int)(y * s);
    int cw = (int)(w * s + 0.5f), ch = (int)(h * s + 0.5f);
    if (!Clips.empty())
    {
        const ClipRect& outer = Clips.back();
        const int x1 = std::min(cx + cw, outer.X + outer.W), y1 = std::min(cy + ch, outer.Y + outer.H);
        cx = std::max(cx, outer.X);
        cy = std::max(cy, outer.Y);
        cw = std::max(0, x1 - cx);
        ch = std::max(0, y1 - cy);
    }
    Clips.push_back({cx, cy, cw, ch});
    ApplyClip();
}

void UiRender::PopClip()
{
    Flush();
    if (!Clips.empty())
        Clips.pop_back();
    ApplyClip();
}

void UiRender::ApplyClip()
{
    if (Clips.empty())
    {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    ClipRect c = Clips.back();
    Screen.RectToSurface(c.X, c.Y, c.W, c.H);
    glEnable(GL_SCISSOR_TEST);
    // GL counts rows from the bottom.
    glScissor(c.X, Screen.SurfaceHeight - (c.Y + c.H), c.W, c.H);
}

UiTexture UiRender::CreateTexture(int width, int height, const u8* rgba, bool nearest)
{
    // Keeps the binding a frame in progress relies on (UiRender::UseTexture).
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);

    UiTexture t;
    glGenTextures(1, &t.Id);
    glBindTexture(GL_TEXTURE_2D, t.Id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nearest ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nearest ? GL_NEAREST : GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    t.Width = width;
    t.Height = height;
    glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
    return t;
}

void UiRender::DeleteTexture(UiTexture& texture)
{
    if (texture.Id)
        glDeleteTextures(1, &texture.Id);
    texture = UiTexture();
}

}

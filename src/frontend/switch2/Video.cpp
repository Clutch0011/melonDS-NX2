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

#include "Video.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>

#include <switch.h>

#include "NDS.h"
#include "OpenGLSupport.h"
#include "Platform.h"

#include "Canvas.h"
#include "UiRender.h"
#include "Util.h"

using namespace melonDS;
using melonDS::Platform::Log;
using melonDS::Platform::LogLevel;

namespace Switch2
{

namespace
{

// The layer's image slots that the swapchain uses (hardware: 7 in rotation
// with the driver queue, 4 with one frame; the rest are always free).
constexpr u64 kSwapchainSlots = 0xFF;

// Same drawing as the Qt frontend (src/frontend/qt_sdl/main_shaders.h):
// vertices are in DS screen pixels and uTransform comes from ScreenLayout.
const char* kScreenVS = R"(#version 330 core
uniform vec2 uScreenSize; // of the view
uniform mat2x3 uTransform;
uniform mat2 uTurn; // View::Matrix

layout(location = 0) in vec2 vPosition;
layout(location = 1) in vec3 vTexcoord;

out vec3 fTexcoord;

void main()
{
    vec2 pos = vec3(vPosition, 1.0) * uTransform;
    pos = ((pos * 2.0) / uScreenSize) - 1.0;
    gl_Position = vec4(uTurn * vec2(pos.x, -pos.y), 0.0, 1.0);
    fTexcoord = vTexcoord;
}
)";

const char* kScreenFS = R"(#version 330 core
uniform sampler2DArray ScreenTex;

in vec3 fTexcoord;
out vec4 oColor;

void main()
{
    oColor = vec4(texture(ScreenTex, fTexcoord).rgb, 1.0);
}
)";

// A textured rectangle given in normalized device coordinates, drawn as a
// 4-vertex strip without vertex buffers.
const char* kCanvasVS = R"(#version 330 core
uniform vec4 uRect; // left, bottom, right, top
uniform mat2 uTurn; // View::Matrix

out vec2 fTexcoord;

void main()
{
    vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    gl_Position = vec4(uTurn * mix(uRect.xy, uRect.zw, corner), 0.0, 1.0);
    fTexcoord = vec2(corner.x, 1.0 - corner.y);
}
)";

// Keeps the canvas alpha: the overlay is drawn with blending, the ROM list
// (all opaque) without.
const char* kCanvasFS = R"(#version 330 core
uniform sampler2D CanvasTex;

in vec2 fTexcoord;
out vec4 oColor;

void main()
{
    oColor = texture(CanvasTex, fTexcoord);
}
)";

// The overlay is scaled by whole steps of this many surface lines
// (1x at 720p, 2x at 1080p) and kept this far from the corner.
constexpr int kOverlayScaleStep = 540;
constexpr int kOverlayMargin = 8;

int OverlayScale(int surfaceHeight)
{
    return std::max(1, surfaceHeight / kOverlayScaleStep);
}

// Position (x, y) and texture coordinate (s, t, layer) of the two quads:
// the top screen in layer 0, the bottom screen in layer 1.
const float kScreenVertices[] = {
    0.f,   0.f,    0.f, 0.f, 0.f,
    0.f,   192.f,  0.f, 1.f, 0.f,
    256.f, 192.f,  1.f, 1.f, 0.f,
    0.f,   0.f,    0.f, 0.f, 0.f,
    256.f, 192.f,  1.f, 1.f, 0.f,
    256.f, 0.f,    1.f, 0.f, 0.f,

    0.f,   0.f,    0.f, 0.f, 1.f,
    0.f,   192.f,  0.f, 1.f, 1.f,
    256.f, 192.f,  1.f, 1.f, 1.f,
    0.f,   0.f,    0.f, 0.f, 1.f,
    256.f, 192.f,  1.f, 1.f, 1.f,
    256.f, 0.f,    1.f, 0.f, 1.f,
};

void* GetGLProc(const char* name)
{
    return reinterpret_cast<void*>(eglGetProcAddress(name));
}

GLuint CompileShader(GLenum type, const char* source, const char* name)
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
        Log(LogLevel::Error, "Shader %s failed to compile:\n%s\n", name, log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint LinkProgram(const char* vs, const char* fs, const char* name)
{
    GLuint vertex = CompileShader(GL_VERTEX_SHADER, vs, name);
    GLuint fragment = CompileShader(GL_FRAGMENT_SHADER, fs, name);
    if (!vertex || !fragment)
        return 0;

    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[1024];
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        Log(LogLevel::Error, "Program %s failed to link:\n%s\n", name, log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

// glClipControl is GL 4.5, which the frontend's glad does not load.
constexpr GLenum kGL_NEGATIVE_ONE_TO_ONE = 0x935E;
constexpr GLenum kGL_ZERO_TO_ONE = 0x935F;
typedef void (APIENTRY* ClipControlProc)(GLenum origin, GLenum depth);

// The depth a quad at clip-space z/w lands at in a depth texture like the
// core's 3D depth buffer (GL_DEPTH24_STENCIL8), read back directly and
// through texelFetch (as the core's fog pass reads it); written[i] is false
// when the quad was clipped away. GL's default mapping is (z/w + 1) / 2.
constexpr int kDepthProbes = 5;
const float kProbeZ[kDepthProbes] = {-0.9f, -0.5f, 0.0f, 0.5f, 0.5f};
const float kProbeW[kDepthProbes] = {1.0f, 1.0f, 1.0f, 1.0f, 4.0f};

struct DepthProbe
{
    float Buffer[kDepthProbes] = {};
    float Sampled[kDepthProbes] = {};
    bool Written[kDepthProbes] = {};
    GLenum Status = 0, Error = 0;

    // As GL's default mapping wants, to within the precision of a 24-bit buffer.
    bool Right() const
    {
        for (int i = 0; i < kDepthProbes; i++)
        {
            const float want = (kProbeZ[i] + 1.f) / 2.f;
            if (!Written[i] || fabsf(Buffer[i] - want) > 0.001f || fabsf(Sampled[i] - want) > 0.001f)
                return false;
        }
        return true;
    }

    void Log(const char* what) const
    {
        char line[512];
        int n = snprintf(line, sizeof(line), "gl depth probe (%s): z/w", what);
        for (int i = 0; i < kDepthProbes; i++)
            n += snprintf(line + n, sizeof(line) - n, " %g%s", kProbeZ[i], kProbeW[i] != 1.f ? "(w=4)" : "");
        n += snprintf(line + n, sizeof(line) - n, " -> buffer");
        for (int i = 0; i < kDepthProbes; i++)
            n += Written[i] ? snprintf(line + n, sizeof(line) - n, " %.6f", Buffer[i])
                            : snprintf(line + n, sizeof(line) - n, " clipped");
        n += snprintf(line + n, sizeof(line) - n, ", sampled");
        for (int i = 0; i < kDepthProbes; i++)
            n += snprintf(line + n, sizeof(line) - n, " %.6f", Sampled[i]);
        snprintf(line + n, sizeof(line) - n, " | %s | fbo 0x%x, GL error 0x%x\n", Right() ? "right" : "WRONG", Status, Error);
        melonDS::Platform::Log(LogLevel::Info, "%s", line);
    }
};

// convert: the quad's z goes through the conversion that
// melonDS::OpenGL::ZeroToOneClipSpace adds to the core's vertex shaders.
DepthProbe MeasureDepth(bool convert)
{
    static const char* kVSConvert = R"(#version 330 core
#define CONVERT
uniform float uZ;
uniform float uW;
void main()
{
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    gl_Position = vec4(p * uW, uZ * uW, uW);
#ifdef CONVERT
    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;
#endif
}
)";
    // The same without the #define.
    static const std::string kVSPlain = [] {
        std::string v = kVSConvert;
        v.erase(v.find("#define CONVERT\n"), 16);
        return v;
    }();
    const char* kVS = convert ? kVSConvert : kVSPlain.c_str();
    static const char* kFS = R"(#version 330 core
out vec4 oColor;
void main() { oColor = vec4(1.0); }
)";
    static const char* kSampleFS = R"(#version 330 core
uniform sampler2D uDepth;
out vec4 oColor;
void main() { oColor = vec4(texelFetch(uDepth, ivec2(gl_FragCoord.xy), 0).r, 0.0, 0.0, 1.0); }
)";
    DepthProbe r;
    GLuint draw = LinkProgram(kVS, kFS, "depth probe");
    GLuint sample = LinkProgram(kVS, kSampleFS, "depth probe sample");
    if (!draw || !sample)
        return r;

    const int n = kDepthProbes;
    GLuint vao, tex[3], fbo[2];
    glGenVertexArrays(1, &vao);
    glGenTextures(3, tex);
    glGenFramebuffers(2, fbo);
    auto makeTex = [n](GLuint t, GLenum internal, GLenum format, GLenum type) {
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, internal, n, 1, 0, format, type, nullptr);
    };
    makeTex(tex[0], GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8); // as the core's 3D depth buffer
    makeTex(tex[1], GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
    makeTex(tex[2], GL_R32F, GL_RED, GL_FLOAT);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[1], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, tex[0], 0);
    r.Status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

    glBindVertexArray(vao);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
    glClearColor(0, 0, 0, 0);
    glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
    glUseProgram(draw);
    for (int i = 0; i < n; i++)
    {
        glViewport(i, 0, 1, 1);
        glUniform1f(glGetUniformLocation(draw, "uZ"), kProbeZ[i]);
        glUniform1f(glGetUniformLocation(draw, "uW"), kProbeW[i]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, n, 1, GL_DEPTH_COMPONENT, GL_FLOAT, r.Buffer);
    u8 color[kDepthProbes * 4] = {};
    glReadPixels(0, 0, n, 1, GL_RGBA, GL_UNSIGNED_BYTE, color);
    for (int i = 0; i < n; i++)
        r.Written[i] = color[i * 4] != 0;

    // The same depth, sampled into a float colour buffer.
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[2], 0);
    glDisable(GL_DEPTH_TEST);
    glViewport(0, 0, n, 1);
    glUseProgram(sample);
    glUniform1f(glGetUniformLocation(sample, "uZ"), 0.f);
    glUniform1f(glGetUniformLocation(sample, "uW"), 1.f);
    glUniform1i(glGetUniformLocation(sample, "uDepth"), 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, n, 1, GL_RED, GL_FLOAT, r.Sampled);
    r.Error = glGetError();

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    glDepthFunc(GL_LESS);
    glDeleteFramebuffers(2, fbo);
    glDeleteTextures(3, tex);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(draw);
    glDeleteProgram(sample);
    return r;
}

// The core's OpenGL renderer writes 3D depth as GL's clip-space z and its fog
// and edge marking read the depth buffer back, so they need GL's mapping.
// OunceVK's zink on NVK (Mesa 26.2.2) maps clip-space depth from [-1, 1] to
// [0, 1] twice: z/w 0 lands at 0.75, not 0.5 (Log 34). Depth tests still
// work (the order is kept), but every depth the fog reads is too far, so the
// fog covers everything. With glClipControl(GL_ZERO_TO_ONE) it maps right
// (z/w 0 at 0, below 0 clipped, Log 35), so where the default mapping
// measures wrong, this switches to that and has the core's vertex shaders
// convert z themselves (melonDS::OpenGL::ZeroToOneClipSpace), which gives
// GL's default depth and clipping; kept only if that then measures right.
// A driver without the bug measures right at once and is left alone.
void CheckDepthMapping()
{
    const DepthProbe plain = MeasureDepth(false);
    plain.Log("default");
    if (plain.Right())
        return;
    auto clipControl = reinterpret_cast<ClipControlProc>(eglGetProcAddress("glClipControl"));
    if (!clipControl)
    {
        melonDS::Platform::Log(LogLevel::Warn, "gl depth: the mapping is wrong and there is no glClipControl\n");
        return;
    }
    clipControl(GL_LOWER_LEFT, kGL_ZERO_TO_ONE);
    const DepthProbe fixed = MeasureDepth(true);
    fixed.Log("zero to one, z converted");
    if (fixed.Right())
    {
        melonDS::OpenGL::ZeroToOneClipSpace = true;
        melonDS::Platform::Log(LogLevel::Info,
            "gl depth: the driver maps the default depth range twice; zero-to-one clip space with converted z\n");
        return;
    }
    clipControl(GL_LOWER_LEFT, kGL_NEGATIVE_ONE_TO_ONE);
    melonDS::Platform::Log(LogLevel::Warn, "gl depth: the mapping is wrong either way; left at the default (3D fog will be off)\n");
}

}

bool Video::Init(int width, int height)
{
    if (!CreateContext(width, height))
    {
        Shutdown();
        return false;
    }

    Log(LogLevel::Info, "GL_VENDOR: %s\n", glGetString(GL_VENDOR));
    Log(LogLevel::Info, "GL_RENDERER: %s\n", glGetString(GL_RENDERER));
    Log(LogLevel::Info, "GL_VERSION: %s\n", glGetString(GL_VERSION));

    if (!CreateResources())
    {
        Shutdown();
        return false;
    }
    CheckDepthMapping();
    return true;
}

bool Video::CreateContext(int width, int height)
{
    Display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (Display == EGL_NO_DISPLAY || !eglInitialize(Display, nullptr, nullptr))
    {
        Log(LogLevel::Error, "eglInitialize failed (0x%x)\n", eglGetError());
        return false;
    }

    if (!eglBindAPI(EGL_OPENGL_API))
    {
        Log(LogLevel::Error, "eglBindAPI(EGL_OPENGL_API) failed (0x%x)\n", eglGetError());
        return false;
    }

    const EGLint configAttribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_NONE,
    };
    EGLConfig config;
    EGLint numConfigs = 0;
    if (!eglChooseConfig(Display, configAttribs, &config, 1, &numConfigs) || numConfigs == 0)
    {
        Log(LogLevel::Error, "eglChooseConfig failed (0x%x)\n", eglGetError());
        return false;
    }

    // The window's size, before the swapchain registers its images: the
    // default is 1280x720 in both modes, which the system scales up to the
    // 1920x1080 handheld screen.
    if (width > 0 && height > 0)
    {
        const Result rc = nwindowSetDimensions(nwindowGetDefault(), (u32)width, (u32)height);
        if (R_FAILED(rc))
            Log(LogLevel::Warn, "window: cannot set %dx%d (0x%x); default size\n", width, height, rc);
    }
    u32 windowW = 0, windowH = 0;
    nwindowGetDimensions(nwindowGetDefault(), &windowW, &windowH);
    Log(LogLevel::Info, "window: %ux%u\n", windowW, windowH);

    Surface = eglCreateWindowSurface(Display, config, (EGLNativeWindowType)nwindowGetDefault(), nullptr);
    if (Surface == EGL_NO_SURFACE)
    {
        Log(LogLevel::Error, "eglCreateWindowSurface failed (0x%x)\n", eglGetError());
        return false;
    }

    // 4.3 core first (zink gives 4.6 either way); 3.3 core is enough for the
    // OpenGL renderer and for presenting.
    const EGLint versions[][2] = {{4, 3}, {3, 3}};
    for (const auto& version : versions)
    {
        const EGLint contextAttribs[] = {
            EGL_CONTEXT_MAJOR_VERSION, version[0],
            EGL_CONTEXT_MINOR_VERSION, version[1],
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
            EGL_NONE,
        };
        Context = eglCreateContext(Display, config, EGL_NO_CONTEXT, contextAttribs);
        if (Context != EGL_NO_CONTEXT)
            break;
        Log(LogLevel::Warn, "No OpenGL %d.%d core context (0x%x)\n", version[0], version[1], eglGetError());
    }
    if (Context == EGL_NO_CONTEXT)
        return false;

    if (!eglMakeCurrent(Display, Surface, Surface, Context))
    {
        Log(LogLevel::Error, "eglMakeCurrent failed (0x%x)\n", eglGetError());
        return false;
    }

    if (!gladLoadGLLoader(GetGLProc))
    {
        Log(LogLevel::Error, "Could not load the OpenGL functions\n");
        return false;
    }

    EGLint w = 0, h = 0;
    eglQuerySurface(Display, Surface, EGL_WIDTH, &w);
    eglQuerySurface(Display, Surface, EGL_HEIGHT, &h);
    bool vsync = eglSwapInterval(Display, 1);
    Log(LogLevel::Info, "EGL surface %dx%d, swap interval 1 %s\n", w, h, vsync ? "set" : "NOT set");
    return true;
}

bool Video::CreateResources()
{
    ScreenProgram = LinkProgram(kScreenVS, kScreenFS, "screen");
    CanvasProgram = LinkProgram(kCanvasVS, kCanvasFS, "canvas");
    if (!ScreenProgram || !CanvasProgram)
        return false;

    glUseProgram(ScreenProgram);
    glUniform1i(glGetUniformLocation(ScreenProgram, "ScreenTex"), 0);
    ScreenSizeLoc = glGetUniformLocation(ScreenProgram, "uScreenSize");
    TransformLoc = glGetUniformLocation(ScreenProgram, "uTransform");
    ScreenTurnLoc = glGetUniformLocation(ScreenProgram, "uTurn");

    glUseProgram(CanvasProgram);
    glUniform1i(glGetUniformLocation(CanvasProgram, "CanvasTex"), 0);
    CanvasRectLoc = glGetUniformLocation(CanvasProgram, "uRect");
    CanvasTurnLoc = glGetUniformLocation(CanvasProgram, "uTurn");

    glGenBuffers(1, &ScreenVertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, ScreenVertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kScreenVertices), kScreenVertices, GL_STATIC_DRAW);

    glGenVertexArrays(1, &ScreenVertexArray);
    glBindVertexArray(ScreenVertexArray);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(2 * sizeof(float)));

    // The canvas quad has no attributes, but core profile needs a bound VAO.
    glGenVertexArrays(1, &CanvasVertexArray);

    glGenTextures(1, &ScreenTexture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, ScreenTexture);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 256, 192, 2, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);

    for (GLuint* texture : {&CanvasTexture, &OverlayTexture})
    {
        glGenTextures(1, texture);
        glBindTexture(GL_TEXTURE_2D, *texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }

    GLenum err = glGetError();
    if (err != GL_NO_ERROR)
    {
        Log(LogLevel::Error, "GL error 0x%x while creating resources\n", err);
        return false;
    }
    return true;
}

void Video::Shutdown()
{
    // Each step logged: see the shutdown in main.cpp.
    Log(LogLevel::Info, "exit: video: flip probe\n");
    Flips.Stop(); // before the layer goes with the window

    if (Context != EGL_NO_CONTEXT)
    {
        Log(LogLevel::Info, "exit: video: GL objects\n");
        if (ScreenTexture) glDeleteTextures(1, &ScreenTexture);
        if (CanvasTexture) glDeleteTextures(1, &CanvasTexture);
        if (OverlayTexture) glDeleteTextures(1, &OverlayTexture);
        if (ThumbTexture) glDeleteTextures(1, &ThumbTexture);
        if (ThumbFramebuffer) glDeleteFramebuffers(1, &ThumbFramebuffer);
        if (ThumbReadFramebuffer) glDeleteFramebuffers(1, &ThumbReadFramebuffer);
        if (ScreenVertexArray) glDeleteVertexArrays(1, &ScreenVertexArray);
        if (CanvasVertexArray) glDeleteVertexArrays(1, &CanvasVertexArray);
        if (ScreenVertexBuffer) glDeleteBuffers(1, &ScreenVertexBuffer);
        if (ScreenProgram) glDeleteProgram(ScreenProgram);
        if (CanvasProgram) glDeleteProgram(CanvasProgram);
        for (int i = 0; i < FenceCount; i++)
            glDeleteSync(Fences[i]);
    }
    FenceCount = 0;
    ScreenTexture = CanvasTexture = OverlayTexture = 0;
    ThumbTexture = ThumbFramebuffer = ThumbReadFramebuffer = 0;
    CanvasTexWidth = CanvasTexHeight = OverlayTexWidth = OverlayTexHeight = 0;
    ScreenVertexArray = CanvasVertexArray = ScreenVertexBuffer = 0;
    ScreenProgram = CanvasProgram = 0;

    if (Display != EGL_NO_DISPLAY)
    {
        Log(LogLevel::Info, "exit: video: eglMakeCurrent\n");
        eglMakeCurrent(Display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        Log(LogLevel::Info, "exit: video: eglDestroyContext\n");
        if (Context != EGL_NO_CONTEXT)
            eglDestroyContext(Display, Context);
        Log(LogLevel::Info, "exit: video: eglDestroySurface\n");
        if (Surface != EGL_NO_SURFACE)
            eglDestroySurface(Display, Surface);
        Log(LogLevel::Info, "exit: video: eglTerminate\n");
        eglTerminate(Display);
        Log(LogLevel::Info, "exit: video: EGL done\n");
    }
    Display = EGL_NO_DISPLAY;
    Context = EGL_NO_CONTEXT;
    Surface = EGL_NO_SURFACE;
}

const char* Video::GLVersion() const
{
    return reinterpret_cast<const char*>(glGetString(GL_VERSION));
}

void Video::BeginFrame()
{
    EGLint w = 0, h = 0;
    eglQuerySurface(Display, Surface, EGL_WIDTH, &w);
    eglQuerySurface(Display, Surface, EGL_HEIGHT, &h);
    if (w != SurfaceWidth || h != SurfaceHeight)
    {
        SurfaceWidth = w;
        SurfaceHeight = h;
        LayoutDirty = true;
        Log(LogLevel::Info, "Surface size %dx%d\n", w, h);
    }

    if (LayoutDirty)
        UpdateLayout();

    // The core's OpenGL renderer leaves its own state behind. A sampler
    // object left bound would override the screen texture's filtering
    // (Settings > Display > Filtering): unbind unit 0's.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindSampler(0, 0);

    glViewport(0, 0, SurfaceWidth, SurfaceHeight);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glActiveTexture(GL_TEXTURE0);
}

void Video::UpdateLayout()
{
    ScreenView = {Screens.Turn, SurfaceWidth, SurfaceHeight};
    SetupLayout(Layout, Screens, ScreenView, AutoSizing);
    NumScreens = Layout.GetScreenTransforms(ScreenMatrix[0], ScreenKind);
    float top = (float)ScreenView.Height();
    for (int i = 0; i < NumScreens; i++)
        for (const float x : {0.f, 256.f})
            for (const float y : {0.f, 192.f})
                top = std::min(top, x * ScreenMatrix[i][1] + y * ScreenMatrix[i][3] + ScreenMatrix[i][5]);
    SpaceAbove = std::max(0, (int)top);
    LayoutDirty = false;
}

Video::OverlayRoom Video::GetOverlayRoom()
{
    if (!SurfaceWidth || !SurfaceHeight)
        return {};
    if (LayoutDirty)
        UpdateLayout();
    const int scale = OverlayScale(SurfaceHeight);
    return {std::max(0, ScreenView.Width() - 2 * kOverlayMargin) / scale,
            ScreenView.Tall() ? SpaceAbove / scale : OverlayRoom::NoLimit};
}

void Video::SetDisplay(const DisplaySettings& display)
{
    if (display == Screens)
        return;
    if (display.Layout != Screens.Layout || display.Turn != Screens.Turn || display.Rotation != Screens.Rotation)
        Log(LogLevel::Info, "Screen layout: %s, view turned %d, pictures turned %d\n", LayoutName(display.Layout),
            display.Turn * 90, (int)display.Rotation * 90);
    Screens = display;
    LayoutDirty = true;
}

const char* LayoutName(ScreenLayoutType layout)
{
    switch (layout)
    {
    case screenLayout_Natural: return "natural";
    case screenLayout_Vertical: return "vertical";
    case screenLayout_Horizontal: return "side by side";
    case screenLayout_Hybrid: return "hybrid";
    default: return "?";
    }
}

const char* FrameQueueName(FrameQueue queue)
{
    switch (queue)
    {
    case FrameQueue::OneFrame: return "one frame";
    case FrameQueue::Driver: return "driver";
    default: return "?";
    }
}

const char* LatencyKeyName(int key)
{
    switch (key)
    {
    case (int)FrameQueue::OneFrame: return "one frame";
    case (int)FrameQueue::Driver: return "driver";
    case (int)FrameQueue::Count + (int)FrameQueue::OneFrame: return "one frame, delay";
    case (int)FrameQueue::Count + (int)FrameQueue::Driver: return "driver, delay";
    default: return "?";
    }
}

void Video::SetFrameQueue(FrameQueue queue)
{
    Queue = queue;
    Log(LogLevel::Info, "frame queue: %s\n", FrameQueueName(queue));
}

// Placed before the swap, so that the swap's flush submits it: it passes
// once the GPU has drawn the frame, which needs a free swapchain image.
void Video::PushFence()
{
    if (FenceCount == kMaxFences)
    {
        glDeleteSync(Fences[0]);
        std::copy(Fences + 1, Fences + kMaxFences, Fences);
        FenceCount--;
    }
    Fences[FenceCount++] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

u64 Video::WaitPrevious(bool wait, const std::function<void()>& meanwhile)
{
    // The GPU passes the fences in order: drop the ones behind it.
    int done = 0;
    while (done < FenceCount)
    {
        const GLenum r = glClientWaitSync(Fences[done], GL_SYNC_FLUSH_COMMANDS_BIT, 0);
        if (r == GL_TIMEOUT_EXPIRED)
            break;
        glDeleteSync(Fences[done]);
        done++;
    }
    std::copy(Fences + done, Fences + FenceCount, Fences);
    FenceCount -= done;

    Stats.Frames++;
    Stats.Pending[std::min(FenceCount, PresentStats::kMaxCount)]++;

    if (Queue != FrameQueue::OneFrame || FenceCount == 0 || !wait)
        return 0;

    // Waiting for the newest fence covers the older ones. The display stops
    // taking frames during the HOME menu: keep waiting then (as the swap did
    // in the driver queue), so that the game does not run on without a
    // screen and pile up sound; give up only after a few seconds.
    constexpr u64 kStepNS = 100'000'000;
    constexpr u64 kMaxWaitUS = 5'000'000;
    const u64 start = TimeUS();
    GLenum r = GL_TIMEOUT_EXPIRED;
    while (r == GL_TIMEOUT_EXPIRED && TimeUS() - start < kMaxWaitUS)
    {
        if (meanwhile)
            meanwhile();
        r = glClientWaitSync(Fences[FenceCount - 1], GL_SYNC_FLUSH_COMMANDS_BIT, meanwhile ? 500'000 : kStepNS);
    }
    if (r != GL_TIMEOUT_EXPIRED)
    {
        // The newest fence is the previous frame's: the GPU drew it just now.
        if (Pending.Valid)
            Pending.GpuDoneTick = armGetSystemTick();
        for (int i = 0; i < FenceCount; i++)
            glDeleteSync(Fences[i]);
        FenceCount = 0;
    }
    const u64 waited = TimeUS() - start;
    if (waited > kStepNS / 1000)
    {
        Stats.LongWaits++;
        Stats.LongestWaitUS = std::max(Stats.LongestWaitUS, waited);
        Log(LogLevel::Info, "present: waited %.0f ms for the GPU%s\n", waited / 1000.0,
            r == GL_TIMEOUT_EXPIRED ? " and gave up" : "");
    }
    return waited;
}

// The display layer's free image slots: those it does not hold (queued or
// on screen). A read-only query on the layer that the swapchain presents to;
// its availability notification is left alone for the swapchain.
bool Video::ReadLayer(u64& freeSlots)
{
    if (!LayerProbe)
        return false;

    if (!Layer)
    {
        Vi2Layer* layer = nullptr;
        const Result rc = nwindowGetVi2Layer(nwindowGetDefault(), &layer);
        if (R_FAILED(rc) || !layer)
        {
            Log(LogLevel::Warn, "present: cannot get the VI2 layer (0x%x); no slot statistics\n", rc);
            LayerProbe = false;
            return false;
        }
        Layer = layer;
    }

    const u64 start = armGetSystemTick();
    const Result rc = vi2GetLayerAvailability(static_cast<Vi2Layer*>(Layer), &freeSlots);
    const u64 us = armTicksToNs(armGetSystemTick() - start) / 1000;
    if (R_FAILED(rc))
    {
        Log(LogLevel::Warn, "present: vi2GetLayerAvailability failed (0x%x); no slot statistics\n", rc);
        LayerProbe = false;
        return false;
    }
    Stats.Probes++;
    Stats.ProbeUS += us;
    Stats.ProbeMaxUS = std::max(Stats.ProbeMaxUS, us);
    return true;
}

void Video::MarkInput()
{
    InputTick = armGetSystemTick();
}

void Video::SetLatencyActive(bool active, bool keepSession)
{
    Flips.SetActive(active, keepSession);
    UnknownSlots = 0;
    Pending = PendingFrame();
}

LatencyStats Video::TakeLatencyStats()
{
    LatencyStats out = Flips.TakeStats();
    out.UnknownSlots = UnknownSlots;
    UnknownSlots = 0;
    return out;
}

void Video::TakeLatencySession(LatencySummary out[LatencyStats::kKeys])
{
    Flips.TakeSession(out);
}

PresentStats Video::TakePresentStats()
{
    PresentStats out = Stats;
    Stats = PresentStats();
    return out;
}

bool Video::MapTouch(int& x, int& y)
{
    if (LayoutDirty)
        return false;
    ScreenView.FromSurface(x, y);
    return Layout.GetTouchCoords(x, y, false);
}

const float* Video::BottomScreen() const
{
    const float* found = nullptr;
    float largest = 0;
    for (int i = 0; i < NumScreens && !LayoutDirty; i++)
    {
        const float* m = ScreenMatrix[i];
        const float area = fabsf(m[0] * m[3] - m[1] * m[2]);
        if (ScreenKind[i] == 1 && area > largest)
        {
            found = m;
            largest = area;
        }
    }
    return found;
}

void Video::UploadCanvas(GLuint texture, int& texWidth, int& texHeight, const Canvas& canvas)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    if (canvas.Width() != texWidth || canvas.Height() != texHeight)
    {
        texWidth = canvas.Width();
        texHeight = canvas.Height();
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, texWidth, texHeight, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, texWidth, texHeight, GL_BGRA, GL_UNSIGNED_BYTE, canvas.Pixels());
}

void Video::DrawCanvasTexture(GLuint texture, float left, float bottom, float right, float top, const View& view)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    glUseProgram(CanvasProgram);
    glUniform4f(CanvasRectLoc, left, bottom, right, top);
    glUniformMatrix2fv(CanvasTurnLoc, 1, GL_FALSE, view.Matrix());
    glBindVertexArray(CanvasVertexArray);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Video::PresentEmulator(NDS& nds, const Canvas* overlay, bool overlayChanged,
                            UiRender* ui, const std::function<void(UiRender&)>& drawUi)
{
    const u64 start = TimeUS();

    // Auto sizing, guessed as in the Qt frontend: POWCNT1 bit 15 tells
    // which screen the main 2D engine (the one with 3D) draws on. When it
    // flips every frame, the game shows 3D on both screens.
    MainScreenHistory[2] = MainScreenHistory[1];
    MainScreenHistory[1] = MainScreenHistory[0];
    MainScreenHistory[0] = nds.PowerControl9 >> 15;
    ScreenSizing guess;
    if (MainScreenHistory[0] == MainScreenHistory[2] && MainScreenHistory[0] != MainScreenHistory[1])
        guess = screenSizing_Even;
    else
        guess = MainScreenHistory[0] == 1 ? screenSizing_EmphTop : screenSizing_EmphBot;
    if (guess != AutoSizing)
    {
        AutoSizing = guess;
        if (Screens.Sizing == screenSizing_Auto)
            LayoutDirty = true;
    }

    BeginFrame();
    DrawScreens(nds);

    if (overlay)
    {
        if (overlayChanged || OverlayTexWidth != overlay->Width() || OverlayTexHeight != overlay->Height())
            UploadCanvas(OverlayTexture, OverlayTexWidth, OverlayTexHeight, *overlay);

        const int scale = OverlayScale(SurfaceHeight);
        const int viewWidth = ScreenView.Width(), viewHeight = ScreenView.Height();
        // Closer to the edge where it fits above the screens only like that:
        // side by side, all of its lines are 176 of 180 pixels at 1080p.
        const int spare = SpaceAbove - OverlayTexHeight * scale;
        const int marginY = spare < 0 && !ScreenView.Tall() ? kOverlayMargin : std::clamp(spare / 2, 0, kOverlayMargin);
        const float left = -1.f + 2.f * kOverlayMargin / viewWidth;
        const float top = 1.f - 2.f * marginY / viewHeight;
        const float right = left + 2.f * OverlayTexWidth * scale / viewWidth;
        const float bottom = top - 2.f * OverlayTexHeight * scale / viewHeight;

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        DrawCanvasTexture(OverlayTexture, left, bottom, right, top, ScreenView);
        glDisable(GL_BLEND);
    }

    if (ui && drawUi)
    {
        ui->Begin(SurfaceWidth, SurfaceHeight, Screens.Turn);
        drawUi(*ui);
        ui->End();
    }

    // Before the fence: the read-back waits for the GPU itself.
    CaptureBeforeSwap();
    PushFence();

    // The layer's free slots right before this swap. The previous frame was
    // presented in the slot that was free right before its own swap and is
    // held now: its present has reached VI2 by now (it often comes after its
    // eglSwapBuffers returned), and that slot comes free again only once a
    // newer frame replaced it on screen, which is after this swap.
    u64 freeNow = 0;
    const bool haveNow = ReadLayer(freeNow);
    LastHeldBeforeSwap = haveNow ? __builtin_popcountll(~freeNow & kSwapchainSlots) : -1;
    if (Pending.Valid)
    {
        int slot = -1;
        const u64 taken = (haveNow && Pending.HaveFree) ? (Pending.FreeBefore & ~freeNow & kSwapchainSlots) : 0;
        if (__builtin_popcountll(taken) == 1)
            slot = __builtin_ctzll(taken);
        else
            UnknownSlots++;

        if (!Flips.Running() && !FlipsFailed && Layer)
            FlipsFailed = !Flips.Start(Layer);
        Flips.AddFrame(Pending.InputTick, Pending.SwapTick, Pending.GpuDoneTick, slot, Pending.Key);
        Pending.Valid = false;
    }

    const u64 drawn = TimeUS();
    eglSwapBuffers(Display, Surface);
    const u64 swapTick = armGetSystemTick();
    const u64 swapped = TimeUS();

    Pending.Valid = true;
    Pending.HaveFree = haveNow;
    Pending.FreeBefore = freeNow;
    Pending.InputTick = InputTick;
    Pending.SwapTick = swapTick;
    Pending.GpuDoneTick = 0;
    Pending.Key = LatencyKey();

    u64 freeAfter = 0;
    if (ReadLayer(freeAfter))
    {
        // Held: the frame on screen and those waiting for it. This frame is
        // among them only if its present already reached VI2 (with the driver
        // queue the swap blocks long enough; with one frame it usually has not).
        const u64 busy = ~freeAfter & kSwapchainSlots;
        Stats.BusySlots[std::min(__builtin_popcountll(busy), PresentStats::kMaxCount)]++;
        Stats.SlotsSeenBusy |= busy;
    }

    LastDraw = drawn - start;
    LastSwap = swapped - drawn;
}

void Video::DrawScreens(NDS& nds)
{
    glUseProgram(ScreenProgram);
    glUniform2f(ScreenSizeLoc, (float)ScreenView.Width(), (float)ScreenView.Height());
    glUniformMatrix2fv(ScreenTurnLoc, 1, GL_FALSE, ScreenView.Matrix());

    void* top = nullptr;
    void* bottom = nullptr;
    if (nds.GPU.GetFramebuffers(&top, &bottom))
    {
        // Software renderer: BGRA framebuffers in RAM.
        glBindTexture(GL_TEXTURE_2D_ARRAY, ScreenTexture);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 256, 192, 1, GL_BGRA, GL_UNSIGNED_BYTE, top);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 1, 256, 192, 1, GL_BGRA, GL_UNSIGNED_BYTE, bottom);
    }
    else
    {
        // The OpenGL renderer: an array texture of its own.
        glBindTexture(GL_TEXTURE_2D_ARRAY, *static_cast<GLuint*>(top));
    }

    const GLint filter = Screens.Linear ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, filter);

    glBindVertexArray(ScreenVertexArray);
    for (int i = 0; i < NumScreens; i++)
    {
        glUniformMatrix2x3fv(TransformLoc, 1, GL_TRUE, ScreenMatrix[i]);
        glDrawArrays(GL_TRIANGLES, ScreenKind[i] == 0 ? 0 : 6, 6);
    }
}

bool Video::ReadTopScreen(NDS& nds, u8* out)
{
    void* top = nullptr;
    void* bottom = nullptr;
    if (nds.GPU.GetFramebuffers(&top, &bottom) || !top)
        return false; // RAM framebuffers: Emulator::TopScreenRGBA
    const GLuint texture = *static_cast<GLuint*>(top);

    while (glGetError() != GL_NO_ERROR) {} // not ours to report

    if (!ThumbFramebuffer)
    {
        glGenTextures(1, &ThumbTexture);
        glBindTexture(GL_TEXTURE_2D, ThumbTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 192, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &ThumbFramebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, ThumbFramebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ThumbTexture, 0);
        glGenFramebuffers(1, &ThumbReadFramebuffer);
    }

    // Layer 0 of the renderer's array texture is the top screen, 256x192
    // times its scale, with the screen's first line in the texture's first
    // row (as Video draws it): glReadPixels gives the rows top to bottom.
    GLint width = 0, height = 0;
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_WIDTH, &width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_HEIGHT, &height);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ThumbReadFramebuffer);
    glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ThumbFramebuffer);
    glDisable(GL_SCISSOR_TEST);
    glBlitFramebuffer(0, 0, width, height, 0, 0, 256, 192, GL_COLOR_BUFFER_BIT,
                      width == 256 ? GL_NEAREST : GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ThumbFramebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 256, 192, GL_RGBA, GL_UNSIGNED_BYTE, out);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    const GLenum err = glGetError();
    if (err != GL_NO_ERROR)
    {
        Log(LogLevel::Warn, "thumbnail: GL error 0x%x reading the %dx%d top screen\n", err, width, height);
        return false;
    }
    for (int i = 0; i < 256 * 192; i++)
        out[i * 4 + 3] = 255;
    return true;
}

bool Video::ReadScreens(NDS& nds, std::vector<u8>& out, int& width, int& height)
{
    void* top = nullptr;
    void* bottom = nullptr;
    if (nds.GPU.GetFramebuffers(&top, &bottom))
    {
        // The software renderer's framebuffers: B, G, R, X bytes.
        if (!top || !bottom)
            return false;
        width = 256;
        height = 192;
        out.resize(width * height * 4 * 2);
        const u8* screens[2] = {static_cast<const u8*>(top), static_cast<const u8*>(bottom)};
        for (int s = 0; s < 2; s++)
        {
            u8* dst = out.data() + s * width * height * 4;
            for (int i = 0; i < width * height; i++)
            {
                dst[i * 4 + 0] = screens[s][i * 4 + 2];
                dst[i * 4 + 1] = screens[s][i * 4 + 1];
                dst[i * 4 + 2] = screens[s][i * 4 + 0];
                dst[i * 4 + 3] = 255;
            }
        }
        return true;
    }
    if (!top)
        return false;

    // An OpenGL renderer's 2-layer array texture (0 top, 1 bottom), each
    // screen's first line in the texture's first row (see ReadTopScreen).
    const GLuint texture = *static_cast<GLuint*>(top);
    while (glGetError() != GL_NO_ERROR) {} // not ours to report
    if (!ThumbReadFramebuffer)
        glGenFramebuffers(1, &ThumbReadFramebuffer);
    GLint w = 0, h = 0;
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_HEIGHT, &h);
    if (w <= 0 || h <= 0)
        return false;
    width = w;
    height = h;
    out.resize((size_t)w * h * 4 * 2);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ThumbReadFramebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    for (int layer = 0; layer < 2; layer++)
    {
        glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data() + (size_t)layer * w * h * 4);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR)
    {
        Log(LogLevel::Warn, "usb link: GL error 0x%x reading the %dx%d screens\n", err, w, h);
        return false;
    }
    for (size_t i = 0; i < out.size(); i += 4)
        out[i + 3] = 255;
    return true;
}

void Video::CaptureBeforeSwap()
{
    if (!CaptureWanted)
        return;
    CaptureWanted = false;
    while (glGetError() != GL_NO_ERROR) {} // not ours to report
    const size_t row = (size_t)SurfaceWidth * 4;
    CapturePixels.resize(row * SurfaceHeight);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, SurfaceWidth, SurfaceHeight, GL_RGBA, GL_UNSIGNED_BYTE, CapturePixels.data());
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR)
    {
        Log(LogLevel::Warn, "usb link: GL error 0x%x reading the display\n", err);
        CapturePixels.clear();
    }
    else
    {
        // GL's rows go bottom to top.
        std::vector<u8> line(row);
        for (int y = 0; y < SurfaceHeight / 2; y++)
        {
            u8* a = CapturePixels.data() + y * row;
            u8* b = CapturePixels.data() + (SurfaceHeight - 1 - y) * row;
            memcpy(line.data(), a, row);
            memcpy(a, b, row);
            memcpy(b, line.data(), row);
        }
        for (size_t i = 3; i < CapturePixels.size(); i += 4)
            CapturePixels[i] = 255;
    }
    CaptureReady = true;
}

bool Video::TakeCapture(std::vector<u8>& out, int& width, int& height)
{
    if (!CaptureReady)
        return false;
    CaptureReady = false;
    out = std::move(CapturePixels);
    CapturePixels.clear();
    width = SurfaceWidth;
    height = SurfaceHeight;
    return true;
}

void Video::PresentPaused(NDS& nds, UiRender& ui, const std::function<void(UiRender&)>& draw)
{
    BeginFrame();
    DrawScreens(nds);
    ui.Begin(SurfaceWidth, SurfaceHeight, Screens.Turn);
    draw(ui);
    ui.End();
    // A fence as for a game frame, so that WaitPrevious keeps the display's
    // queue as short during the menu as during the game: without it the
    // menu filled all seven slots, and the first frame after it waited
    // 66 ms for them to drain.
    PushFence();
    CaptureBeforeSwap();
    eglSwapBuffers(Display, Surface);
}

void Video::PresentUi(UiRender& ui, const std::function<void(UiRender&)>& draw)
{
    BeginFrame();
    ui.Begin(SurfaceWidth, SurfaceHeight, Screens.Turn);
    draw(ui);
    ui.End();
    CaptureBeforeSwap();
    eglSwapBuffers(Display, Surface);
}

void Video::PresentCanvas(const Canvas& canvas)
{
    BeginFrame();

    UploadCanvas(CanvasTexture, CanvasTexWidth, CanvasTexHeight, canvas);

    // Largest whole-number scale that fits, centered.
    int scale = std::max(1, std::min(SurfaceWidth / CanvasTexWidth, SurfaceHeight / CanvasTexHeight));
    float w = (float)(CanvasTexWidth * scale) / SurfaceWidth;
    float h = (float)(CanvasTexHeight * scale) / SurfaceHeight;
    DrawCanvasTexture(CanvasTexture, -w, -h, w, h, View());

    CaptureBeforeSwap();
    eglSwapBuffers(Display, Surface);
}

}

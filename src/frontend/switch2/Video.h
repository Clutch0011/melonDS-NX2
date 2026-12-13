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

#ifndef SWITCH2_VIDEO_H
#define SWITCH2_VIDEO_H

#include <functional>

#include <EGL/egl.h>
#include <switch/types.h>

#include "frontend/glad/glad.h"
#include "FlipProbe.h"
#include "ScreenLayout.h"
#include "View.h"

namespace melonDS { class NDS; }

namespace Switch2
{

class Canvas;
class UiRender;

// How far the CPU may run ahead of the GPU, which sets how old the input is
// when a frame reaches the screen. Switched in game with ZL + Right.
enum class FrameQueue
{
    OneFrame, // before reading input, wait until the GPU finished the previous frame (as SW2PS2)
    Driver,   // no wait: eglSwapBuffers blocks once the driver's own queue is full
    Count,
};
const char* FrameQueueName(FrameQueue queue);
// "one frame", "one frame, delay": a key of LatencyStats (Video::LatencyKey).
const char* LatencyKeyName(int key);

// How the DS screens are laid out (the Display settings).
struct DisplaySettings
{
    int Turn = 0;           // View::Turn, for the Switch held turned: all below is as the player sees it
    ScreenLayoutType Layout = screenLayout_Natural;
    ScreenSizing Sizing = screenSizing_Even; // screenSizing_Auto follows the game
    ScreenRotation Rotation = screenRot_0Deg; // the DS's pictures only
    int Gap = 0;            // pixels of the surface at 720p
    bool Swap = false;
    float AspectTop = 1.f;  // width relative to 4:3
    float AspectBottom = 1.f;
    bool Integer = false;
    bool Linear = false;    // filtering

    bool operator==(const DisplaySettings& o) const
    {
        return Turn == o.Turn && Layout == o.Layout && Sizing == o.Sizing && Rotation == o.Rotation && Gap == o.Gap &&
               Swap == o.Swap && AspectTop == o.AspectTop && AspectBottom == o.AspectBottom &&
               Integer == o.Integer && Linear == o.Linear;
    }
};
const char* LayoutName(ScreenLayoutType layout);

// Measurements of the present path since the last Video::TakePresentStats().
struct PresentStats
{
    static constexpr int kMaxCount = 8;
    u32 Frames = 0;
    // Earlier frames whose GPU work was not done when a frame started
    // (before any wait), counted by how many.
    u32 Pending[kMaxCount + 1] = {};
    // Image slots the display layer (VI2) holds right after a swap (the
    // frame on screen and those waiting for it), counted by how many, and
    // every slot seen held. The swapchain's images are the low slots.
    u32 BusySlots[kMaxCount + 1] = {};
    u64 SlotsSeenBusy = 0;
    u32 Probes = 0;
    u64 ProbeUS = 0, ProbeMaxUS = 0;
    u32 LongWaits = 0;     // FrameQueue::OneFrame waits over 100 ms (the HOME menu)
    u64 LongestWaitUS = 0;
};

// Desktop OpenGL (Mesa Zink over OunceVK) on the default NWindow, through EGL.
// Draws the DS screens with the layout code shared with the Qt frontend.
class Video
{
public:
    // Draws at width x height in both handheld and docked mode (the system
    // scales it to the screen); 0 keeps the window's default (1280x720).
    bool Init(int width = 0, int height = 0);
    void Shutdown();

    // Draws both DS screens of the console, then the overlay (when not
    // null) in the top-left corner, then drawUi with the UI renderer (when
    // set: messages), both turned with the screens, and presents the frame.
    // The overlay is uploaded again only when overlayChanged is set.
    void PresentEmulator(melonDS::NDS& nds, const Canvas* overlay, bool overlayChanged,
                         UiRender* ui = nullptr, const std::function<void(UiRender&)>& drawUi = nullptr);

    // Draws the console's screens as they are (the game waits) and drawUi
    // over them, and presents the frame: the in-game menu. Not measured as
    // a frame of the game (no latency record); call WaitPrevious before it
    // as for a game frame. turned: the UI turns with the screens
    // (DisplaySettings::Turn), otherwise it is drawn in landscape.
    void PresentPaused(melonDS::NDS& nds, UiRender& ui, bool turned, const std::function<void(UiRender&)>& draw);

    // Draws a frontend screen (the ROM browser), scaled to fit, and presents it.
    void PresentCanvas(const Canvas& canvas);

    // Draws a frontend screen with the UI renderer and presents it.
    void PresentUi(UiRender& ui, const std::function<void(UiRender&)>& draw);

    // Time of the last PresentEmulator, in microseconds: the texture uploads
    // and draw calls, and eglSwapBuffers (which includes waiting for vsync).
    u64 LastDrawUS() const { return LastDraw; }
    u64 LastSwapUS() const { return LastSwap; }

    // Converts a touch position in surface pixels to bottom-screen
    // coordinates. Returns false when the touch is outside the bottom screen.
    bool MapTouch(int& x, int& y);

    // Lays the screens out anew from the next frame on.
    void SetDisplay(const DisplaySettings& display);
    const DisplaySettings& GetDisplay() const { return Screens; }
    // Which screen Auto sizing would make large now (screenSizing_Even when
    // the game shows 3D on both).
    ScreenSizing AutoSizingGuess() const { return AutoSizing; }

    // The eglSwapInterval set by Init (1: present at the next vsync).
    int SwapInterval() const { return Interval; }

    void SetFrameQueue(FrameQueue queue);
    FrameQueue GetFrameQueue() const { return Queue; }

    // Call at the start of each emulated frame, before the input is read.
    // Counts the earlier frames the GPU is still working on and, with
    // FrameQueue::OneFrame and wait set, waits until the previous one is
    // done. Returns the time it waited, in microseconds. Fast-forward does
    // not wait, so that the emulation is not held to the screen's refresh.
    u64 WaitPrevious(bool wait = true);

    PresentStats TakePresentStats();

    // Input-to-flip latency of each emulator frame (see FlipProbe). Call
    // MarkInput right after the input is read; PresentEmulator pairs it with
    // the frame. Measured while active (during a game).
    void MarkInput();
    // keepSession: the in-game menu paused the measurement (see FlipProbe).
    void SetLatencyActive(bool active, bool keepSession = false);
    LatencyStats TakeLatencyStats();
    void TakeLatencySession(LatencySummary out[LatencyStats::kKeys]);
    // Whether the frame delay is in use (see FrameDelay), for the latency
    // statistics only.
    void SetFrameDelay(bool on) { Delay = on; }
    // Image slots the display layer held right before the last emulator
    // frame's swap (the frames on screen and queued before it), -1 if not
    // known. With the one frame queue this stays at its usual count (3) while
    // each frame's swap comes before the refresh that frees its slot.
    int HeldBeforeSwap() const { return LastHeldBeforeSwap; }

    // The current setting, as LatencyStats keeps them apart: the frame queue,
    // and FrameQueue::Count more with the frame delay (LatencyKeyName).
    int LatencyKey() const { return (int)Queue + (Delay ? (int)FrameQueue::Count : 0); }

    // The room for the overlay (PresentEmulator) with the screens as they
    // are now, in pixels of the canvas: the width of the screen as it is
    // turned and, in portrait, the height of the free space above the DS
    // screens (otherwise NoLimit). Empty before the first frame.
    struct OverlayRoom
    {
        static constexpr int NoLimit = -1;
        int Width = 0, Height = NoLimit;
        bool operator!=(const OverlayRoom& o) const { return Width != o.Width || Height != o.Height; }
    };
    OverlayRoom GetOverlayRoom();

    int Width() const { return SurfaceWidth; }
    int Height() const { return SurfaceHeight; }

    // The GL version string of the context, for the log.
    const char* GLVersion() const;

    // The top screen's last picture from an OpenGL renderer's texture,
    // scaled to 256x192 RGBA (alpha 255), for the save state thumbnails.
    // False with the software renderer (Emulator::TopScreenRGBA) or on a GL
    // error.
    bool ReadTopScreen(melonDS::NDS& nds, u8* out);

private:
    bool CreateContext(int width, int height);
    bool CreateResources();
    void BeginFrame();
    void UpdateLayout();
    // The DS screens with the current layout.
    void DrawScreens(melonDS::NDS& nds);

    void PushFence();
    // Reads the layer's free image slots (set bits); false if it cannot.
    bool ReadLayer(u64& freeSlots);

    void UploadCanvas(GLuint texture, int& texWidth, int& texHeight, const Canvas& canvas);
    // Draws a texture over a rectangle in normalized device coordinates of
    // the view.
    void DrawCanvasTexture(GLuint texture, float left, float bottom, float right, float top, const View& view);

    EGLDisplay Display = EGL_NO_DISPLAY;
    EGLContext Context = EGL_NO_CONTEXT;
    EGLSurface Surface = EGL_NO_SURFACE;
    int SurfaceWidth = 0, SurfaceHeight = 0;

    // DS screens: a 2-layer array texture (0 = top, 1 = bottom), as in Qt.
    GLuint ScreenProgram = 0;
    GLint ScreenSizeLoc = -1, TransformLoc = -1, ScreenTurnLoc = -1;
    GLuint ScreenVertexBuffer = 0, ScreenVertexArray = 0;
    GLuint ScreenTexture = 0;

    // Frontend screens.
    GLuint CanvasProgram = 0;
    GLuint CanvasVertexArray = 0;
    GLint CanvasRectLoc = -1, CanvasTurnLoc = -1;
    GLuint CanvasTexture = 0;
    int CanvasTexWidth = 0, CanvasTexHeight = 0;
    GLuint OverlayTexture = 0;
    int OverlayTexWidth = 0, OverlayTexHeight = 0;

    // ReadTopScreen: the renderer's texture layer to read from, and a
    // 256x192 target to scale it into. Made at the first use.
    GLuint ThumbReadFramebuffer = 0;
    GLuint ThumbFramebuffer = 0, ThumbTexture = 0;

    u64 LastDraw = 0, LastSwap = 0;
    int LastHeldBeforeSwap = -1;
    int Interval = 1;

    // One fence per presented emulator frame, set before its swap, oldest
    // first; dropped once the GPU passed it.
    static constexpr int kMaxFences = PresentStats::kMaxCount;
    FrameQueue Queue = FrameQueue::OneFrame;
    bool Delay = false;
    GLsync Fences[kMaxFences] = {};
    int FenceCount = 0;

    // The window's VI2 layer, read for its free image slots (see ProbeLayer).
    void* Layer = nullptr; // Vi2Layer*
    bool LayerProbe = true;
    PresentStats Stats;

    FlipProbe Flips;
    bool FlipsFailed = false;
    u64 InputTick = 0;      // system ticks, from MarkInput
    u32 UnknownSlots = 0;   // since the last TakeLatencyStats

    // The last presented frame, handed to Flips at the next PresentEmulator:
    // its present reaches VI2 on the driver's own thread, often after
    // eglSwapBuffers returned, so its slot is told by the next frame's probe.
    struct PendingFrame
    {
        bool Valid = false;
        bool HaveFree = false;
        u64 FreeBefore = 0;   // the layer's free slots right before its swap
        u64 InputTick = 0, SwapTick = 0;
        u64 GpuDoneTick = 0;  // when the GPU had drawn it (one frame: the next frame's wait), 0 if not known
        int Key = 0;
    };
    PendingFrame Pending;

    static_assert((int)FrameQueue::Count * 2 <= LatencyStats::kKeys,
                  "a latency setting per frame queue, without and with the frame delay");

    ScreenLayout Layout;
    DisplaySettings Screens;
    View ScreenView; // the surface with Screens.Turn, from UpdateLayout
    bool LayoutDirty = true;
    int SpaceAbove = 0; // of the screens, in pixels of ScreenView
    // Auto sizing: which screen the game shows its main picture on, from the
    // last three frames' POWCNT1 (as the Qt frontend guesses it).
    int MainScreenHistory[3] = {};
    ScreenSizing AutoSizing = screenSizing_Even;
    int NumScreens = 0;
    float ScreenMatrix[kMaxScreenTransforms][6]; // to pixels of ScreenView
    int ScreenKind[kMaxScreenTransforms];
};

}

#endif

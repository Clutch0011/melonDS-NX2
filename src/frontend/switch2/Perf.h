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

#ifndef SWITCH2_PERF_H
#define SWITCH2_PERF_H

#include <string>

#include <switch/types.h>

namespace Switch2
{

class Canvas;
struct AudioStats;
struct JITStats;
struct PresentStats;
struct LatencyStats;
struct LatencySummary;
struct DelayStats;
struct RendererStats;

// Where the time of one emulated frame went, in microseconds.
struct FrameTiming
{
    u64 Emulate = 0;  // NDS::RunFrame, in total; of which:
    u64 Render2D = 0; //   the software renderer drawing scanlines (2D layers, compositing),
                      //   or all the OpenGL renderer's work on this thread ("gl")
    u64 Wait3D = 0;   //   waiting for the software 3D render thread
                      //   (the rest is CPU emulation: ARM9, ARM7, geometry, timers...)
    u64 Draw = 0;     // texture uploads and draw calls
    u64 Swap = 0;     // eglSwapBuffers, including any wait for vsync
    u64 GpuWait = 0;  // waiting for the GPU to finish the previous frame (Video::WaitPrevious)
    u64 Delay = 0;    // the frame delay before reading the input (FrameDelay::Wait)
    u64 Sync = 0;     // waiting for audio: Audio::Pace, SyncWait or CapWait
    u64 Save = 0;     // SaveManager::CheckFlush (the file is written on its own thread)
    u64 Total = 0;    // from the end of the previous frame to the end of this one
    int AudioWaiting = -1; // frames of sound waiting (ring + SPU) after the frame was shown
};

// Statistics of a running game. Once a second it logs the frame, thread,
// audio and GPU statistics of that second and refreshes the overlay text;
// frames that take much longer than a display refresh are also logged one
// by one.
class PerfMonitor
{
public:
    void BeginSession(const std::string& name);
    void EndSession();

    // The game waits (the in-game menu): the time until Resume is left out
    // of the session's average and of the next report window.
    void Pause();
    void Resume();

    // The frame pacing in use, for the reports (see main.cpp).
    void SetPacing(const char* name);

    // The CPU clock (MHz, 0 if unknown) and whether the maximum is on (ZL + X),
    // for the reports.
    void SetClock(u32 mhz, bool max);
    // The same for the GPU clock.
    void SetGpuClock(u32 mhz, bool max);

    // The power line of the overlay (PowerMonitor::OverlayText).
    void SetPower(const char* text) { PowerText = text ? text : ""; }

    // Whether the JIT is on, for the reports and the overlay.
    void SetJIT(bool on);

    // The renderer ("software", "opengl 2x", see Emulator::RendererLabel),
    // for the reports and the overlay; gl: Render2D is the OpenGL renderer's
    // time, shown as "gl" instead of "2d".
    void SetRenderer(const std::string& label, bool gl);
    // Logs the OpenGL renderer's statistics of the last report window.
    void LogRenderer(const RendererStats& stats);

    // The frame queue (Video::SetFrameQueue) and swap interval, for the reports.
    void SetPresent(const char* frameQueue, int swapInterval);

    // The frame delay mode (FrameDelay), for the reports, and its statistics
    // of the last report window.
    void SetDelay(const char* mode);
    void LogDelay(const DelayStats& delay);

    // Logs the present path's statistics of the last report window.
    void LogPresent(const PresentStats& present);

    // Logs the input-to-flip latency of the last report window, for the
    // current setting (Video::LatencyKey), and over the session per setting.
    void LogLatency(const LatencyStats& latency, int key);
    void LogLatencySession(const LatencySummary* perKey);

    // Logs the JIT's code-memory statistics of the last report window.
    void LogJIT(const JITStats& jit);

    void AddFrame(const FrameTiming& t);

    bool ReportDue() const;
    void Report(const AudioStats& audio);

    // Draws the latest statistics for the overlay, resizing the canvas to
    // fit: one line, or with details all of them. Lines wider than maxWidth
    // are broken; where they are higher than maxHeight (negative: no limit)
    // they are put together, and the last of what still does not fit is left
    // out.
    void DrawOverlay(Canvas& canvas, bool details, int maxWidth, int maxHeight) const;

private:
    struct Accum
    {
        u64 Sum = 0;
        u64 Max = 0;
        void Add(u64 v) { Sum += v; if (v > Max) Max = v; }
    };

    // Frame-time buckets: <17, <20, <25, <34, <50, >=50 ms.
    static constexpr int kNumBuckets = 6;

    struct Window
    {
        u32 Frames = 0;
        u64 TotalMin = 0;
        Accum Total, Emulate, Cpu, Render2D, Wait3D, Draw, Swap, GpuWait, Delay, Sync, Save, Other;
        u32 Buckets[kNumBuckets] = {};
        u32 SwapsBlocked = 0;
        u32 HitchesLogged = 0;
        u32 HitchesNotLogged = 0;
    };

    void StartWindow();
    void LogThreads();
    void LogGPU();
    void LogModeIfChanged();
    void TrackVsync(const FrameTiming& t);

    bool Active = false;
    Window Win;
    u64 WindowStart = 0;     // microseconds
    u64 WindowStartTick = 0; // system ticks
    u64 WindowWaitCount = 0; // Switch2::MainThreadWaitCount() at the start
    u64 FrameNumber = 0;

    u64 SessionStart = 0;
    u64 PausedAt = 0;        // 0 while not paused
    u64 SessionPausedUS = 0;
    u64 SessionSlow = 0;     // frames over 20 ms
    u64 SessionVerySlow = 0; // frames over 34 ms (more than two refreshes)
    u64 SessionWorstUS = 0;
    u64 SessionEmulate = 0, SessionCpu = 0, SessionRender2D = 0, SessionWait3D = 0;

    const char* Pacing = "";
    u32 ClockMHz = 0;
    bool ClockMax = false;
    u32 GpuClockMHz = 0;
    bool GpuClockMax = false;
    bool JITOn = false;
    std::string RendererName = "software";
    std::string PowerText;
    const char* RenderLabel = "2d"; // the Render2D stage: "2d", or "gl" with an OpenGL renderer
    const char* Queue = "";
    int Interval = 1;
    const char* Delay = "";
    int LastOperationMode = -1;
    int LastPerformanceMode = -1;

    bool HaveReport = false;
    float FPS = 0.f;
    float FrameAvgMS = 0.f, FrameMaxMS = 0.f;
    float EmuAvgMS = 0.f, CpuAvgMS = 0.f, Render2DAvgMS = 0.f, Wait3DAvgMS = 0.f;
    float SwapAvgMS = 0.f, GpuWaitAvgMS = 0.f, DelayAvgMS = 0.f;
    float SyncAvgMS = 0.f, SyncMaxMS = 0.f;
    u32 SlowFrames = 0;
    u32 Underruns = 0;
    int MainThreadPercent = -1; // -1 when unknown
    int CoreThreadPercent = -1;
    // Free runs: frames in a row whose swap did not wait for the display,
    // as after starting or after a slow scene, when the present queue has
    // room. FreeRunLead models how many frames the run put into that queue
    // (one per frame, less one per refresh, never below zero); when swaps
    // wait again, it estimates the queue's depth.
    u32 FreeRun = 0;
    u64 FreeRunUS = 0;
    double FreeRunLead = 0;
    double FreeRunLeadMax = 0;

    bool HaveRate = false; // Audio::Regulate ran in this window
    float TargetMS = 0.f, LevelMS = 0.f, AdjustPercent = 0.f;
};

}

#endif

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

#include "MicProbe.h"
#include "Log.h"
#include "Util.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace Switch2
{

namespace
{

constexpr size_t kStackSize = 0x10000;
constexpr int kPriority = 0x2D; // just below the main thread

constexpr size_t kNameLength = 0x100; // audin's device names
constexpr int kMaxNames = 8;

constexpr int kBuffers = 4;
constexpr u32 kBufferFrames = 480; // 10 ms at 48 kHz
constexpr u64 kWindowUS = 500000;  // a log line each

constexpr int kNoticeDone = 100;
constexpr int kNoticeFailed = 101;

u64 NowUS()
{
    return armTicksToNs(armGetSystemTick()) / 1000;
}

double DBFS(double level)
{
    return level > 0 ? 20.0 * log10(level / 32768.0) : -120.0;
}

// One of audin's device lists, through the service directly: libnx lists
// only after it has opened the default device, which may be what fails.
void ListWith(Service* srv, u32 cmd, const char* what, u32 attr)
{
    static char names[kMaxNames][kNameLength];
    memset(names, 0, sizeof(names));
    u32 count = 0;
    const Result rc = serviceDispatchOut(srv, cmd, count, .buffer_attrs = {attr | SfBufferAttr_Out},
                                         .buffers = {{names, sizeof(names)}});
    std::string list;
    for (u32 i = 0; R_SUCCEEDED(rc) && i < std::min<u32>(count, kMaxNames); i++)
    {
        names[i][kNameLength - 1] = 0;
        list += std::string(i ? ", \"" : "\"") + names[i] + "\"";
    }
    LogPrint("mic: %s (cmd %u): rc 0x%x, %u device(s) %s\n", what, cmd, rc, count, list.c_str());
}

// What half a second of capture held.
struct Window
{
    u32 Buffers = 0, Bytes = 0, Short = 0;
    u64 MinGapUS = ~0ull, MaxGapUS = 0;
    s32 Peak[2] = {};
    double Sum[2] = {};
    u32 Frames = 0;
};

void WriteWav(const std::vector<s16>& samples, u32 rate, u32 channels)
{
    const std::string path = DataPath("mic-probe.wav");
    FILE* f = fopen(path.c_str(), "wb");
    if (!f)
    {
        LogPrint("mic: cannot write %s\n", path.c_str());
        return;
    }
    const u32 data = (u32)(samples.size() * sizeof(s16));
    const u32 byteRate = rate * channels * 2;
    const u16 align = (u16)(channels * 2), bits = 16, pcm = 1, ch = (u16)channels;
    const u32 riff = 36 + data, fmtLen = 16;
    fwrite("RIFF", 1, 4, f);
    fwrite(&riff, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmtLen, 4, 1, f);
    fwrite(&pcm, 2, 1, f);
    fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f);
    fwrite(&byteRate, 4, 1, f);
    fwrite(&align, 2, 1, f);
    fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&data, 4, 1, f);
    fwrite(samples.data(), 1, data, f);
    fclose(f);
    LogPrint("mic: %s written (%u bytes, %u Hz, %u channel(s))\n", path.c_str(), data, rate, channels);
}

}

struct MicProbe::Part
{
    const char* Name;
    u64 US;
    const char* Notice;
};

namespace
{

const MicProbe::Part kTalk[] = {
    {"speech", 5000000, "Microphone probe: speak normally near the console (5 s)"},
    {"blowing", 5000000, "Microphone probe: now blow into the microphone (5 s)"},
    {"silence", 5000000, "Microphone probe: now stay quiet (5 s)"},
};

const MicProbe::Part kBlow[] = {
    {"ready", 3000000, "Microphone probe: stay quiet, then blow when asked (3 s)"},
    {"blowing", 10000000, "Microphone probe: blow into the microphone without stopping (10 s)"},
    {"silence", 3000000, "Microphone probe: stop and stay quiet (3 s)"},
};

}

bool MicProbe::Start(const std::string& mode)
{
    if (Running)
        return true;
    if (mode == "blow")
    {
        Parts = kBlow;
        PartCount = sizeof(kBlow) / sizeof(kBlow[0]);
    }
    else
    {
        Parts = kTalk;
        PartCount = sizeof(kTalk) / sizeof(kTalk[0]);
    }
    Quit = false;
    const int core = NextWorkerCore();
    const Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_FAILED(rc) || R_FAILED(threadStart(&Worker)))
    {
        LogPrint("mic: cannot start the probe thread (0x%x)\n", rc);
        if (R_SUCCEEDED(rc))
            threadClose(&Worker);
        return false;
    }
    RegisterThread("mic probe", Worker.handle, core);
    Running = true;
    return true;
}

void MicProbe::Stop()
{
    if (!Running)
        return;
    Quit = true;
    threadWaitForExit(&Worker);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
}

bool MicProbe::TakeNotice(std::string& text)
{
    const int n = Notice.exchange(0);
    if (n >= 1 && n <= PartCount)
        text = Parts[n - 1].Notice;
    else if (n == kNoticeDone)
        text = "Microphone probe: done; results in melonDS.log and mic-probe.wav";
    else if (n == kNoticeFailed)
        text = "Microphone probe: the microphone did not open (see melonDS.log)";
    else
        return false;
    return true;
}

void MicProbe::ThreadEntry(void* arg)
{
    static_cast<MicProbe*>(arg)->Run();
}

void MicProbe::Run()
{
    LogPrint("mic: probe started (%s)\n", Parts == kBlow ? "long blow" : "speech, blowing, silence");
    ListDevices();
    if (!Quit)
        Capture();
    if (!Quit)
        Reopen();
    LogPrint("mic: probe finished\n");
}

void MicProbe::ListDevices()
{
    Service srv;
    const Result rc = smGetService(&srv, "audin:u");
    LogPrint("mic: service audin:u: rc 0x%x\n", rc);
    if (R_FAILED(rc))
        return;
    ListWith(&srv, 0, "ListAudioIns", SfBufferAttr_HipcMapAlias);
    ListWith(&srv, 2, "ListAudioInsAuto", SfBufferAttr_HipcAutoSelect);
    ListWith(&srv, 4, "ListAudioInsAutoFiltered", SfBufferAttr_HipcAutoSelect);
    serviceClose(&srv);
}

void MicProbe::Capture()
{
    u64 t = NowUS();
    Result rc = audinInitialize(); // opens the default device
    const double openMS = (NowUS() - t) / 1000.0;
    if (R_FAILED(rc))
    {
        LogPrint("mic: the default device did not open: rc 0x%x (module %u, description %u) in %.1f ms\n", rc,
                 R_MODULE(rc), R_DESCRIPTION(rc), openMS);
        Notice = kNoticeFailed;
        return;
    }
    const u32 rate = audinGetSampleRate();
    const u32 channels = std::clamp<u32>(audinGetChannelCount(), 1, 2);
    LogPrint("mic: default device open in %.1f ms: %u Hz, %u channel(s), format %d, state %d\n", openMS, rate,
             audinGetChannelCount(), (int)audinGetPcmFormat(), (int)audinGetDeviceState());

    const u32 bytes = kBufferFrames * channels * sizeof(s16);
    const u32 size = (bytes + 0xFFF) & ~0xFFFu;
    AudioInBuffer buffers[kBuffers] = {};
    void* memory[kBuffers] = {};
    for (int i = 0; i < kBuffers; i++)
    {
        memory[i] = aligned_alloc(0x1000, size);
        memset(memory[i], 0, size);
        buffers[i].buffer = memory[i];
        buffers[i].buffer_size = size;
        buffers[i].data_size = bytes;
        const Result rcAppend = audinAppendAudioInBuffer(&buffers[i]);
        if (R_FAILED(rcAppend))
            LogPrint("mic: append buffer %d: rc 0x%x\n", i, rcAppend);
    }

    t = NowUS();
    rc = audinStartAudioIn();
    LogPrint("mic: start: rc 0x%x in %.1f ms\n", rc, (NowUS() - t) / 1000.0);

    std::vector<s16> recorded;
    u64 totalUS = 0;
    for (int i = 0; i < PartCount; i++)
        totalUS += Parts[i].US;
    recorded.reserve((size_t)rate * channels * (totalUS / 1000000 + 1));
    const u64 start = NowUS();
    u64 firstUS = 0, lastUS = 0, windowStart = start;
    u32 timeouts = 0, errors = 0, total = 0;
    int part = 0;
    Notice = 1;
    Window w;
    while (R_SUCCEEDED(rc) && !Quit)
    {
        const u64 now = NowUS();
        if (now - start >= totalUS)
            break;
        int nowPart = 0;
        for (u64 end = Parts[0].US; nowPart < PartCount - 1 && now - start >= end; end += Parts[nowPart].US)
            nowPart++;
        if (nowPart != part)
        {
            part = nowPart;
            Notice = 1 + part;
        }

        AudioInBuffer* released = nullptr;
        u32 count = 0;
        const Result rcWait = audinWaitCaptureFinish(&released, &count, 100000000ull);
        if (R_FAILED(rcWait))
        {
            if (rcWait == KERNELRESULT(TimedOut))
                timeouts++;
            else if (errors++ < 5)
                LogPrint("mic: wait: rc 0x%x\n", rcWait);
            continue;
        }
        while (count > 0 && released)
        {
            const u64 at = NowUS();
            if (!firstUS)
                firstUS = at;
            if (lastUS)
            {
                w.MinGapUS = std::min(w.MinGapUS, at - lastUS);
                w.MaxGapUS = std::max(w.MaxGapUS, at - lastUS);
            }
            lastUS = at;
            total++;
            w.Buffers++;
            w.Bytes += (u32)released->data_size;
            if (released->data_size < bytes)
                w.Short++;
            const s16* s = (const s16*)released->buffer;
            const u32 frames = (u32)(released->data_size / (channels * sizeof(s16)));
            for (u32 i = 0; i < frames; i++)
                for (u32 c = 0; c < channels; c++)
                {
                    const s32 v = s[i * channels + c];
                    w.Peak[c] = std::max(w.Peak[c], v < 0 ? -v : v);
                    w.Sum[c] += (double)v * v;
                }
            w.Frames += frames;
            recorded.insert(recorded.end(), s, s + frames * channels);

            released->data_size = bytes;
            const Result rcAppend = audinAppendAudioInBuffer(released);
            if (R_FAILED(rcAppend) && errors++ < 5)
                LogPrint("mic: append again: rc 0x%x\n", rcAppend);
            released = nullptr;
            count = 0;
            if (R_FAILED(audinGetReleasedAudioInBuffer(&released, &count)))
                break;
        }

        if (NowUS() - windowStart >= kWindowUS)
        {
            auto rms = [&](int c) { return w.Frames ? sqrt(w.Sum[c] / w.Frames) : 0.0; };
            LogPrint("mic: %.1f s (%s): buffers %u (%u bytes, %u short), gaps %.1f-%.1f ms | left peak %.1f rms %.1f "
                     "dBFS | right peak %.1f rms %.1f dBFS\n",
                     (NowUS() - start) / 1e6, Parts[part].Name, w.Buffers,
                     w.Bytes, w.Short, w.MinGapUS == ~0ull ? 0.0 : w.MinGapUS / 1000.0, w.MaxGapUS / 1000.0,
                     DBFS(w.Peak[0]), DBFS(rms(0)), channels > 1 ? DBFS(w.Peak[1]) : 0.0,
                     channels > 1 ? DBFS(rms(1)) : 0.0);
            w = Window();
            windowStart = NowUS();
        }
    }
    const double seconds = (NowUS() - start) / 1e6;
    LogPrint("mic: captured %u buffers in %.2f s (%.1f per second), first after %.1f ms, %u waits timed out, %u "
             "errors\n",
             total, seconds, seconds > 0 ? total / seconds : 0.0, firstUS ? (firstUS - start) / 1000.0 : -1.0,
             timeouts, errors);

    t = NowUS();
    const Result rcStop = audinStopAudioIn();
    audinExit();
    LogPrint("mic: stop rc 0x%x, closed in %.1f ms\n", rcStop, (NowUS() - t) / 1000.0);
    for (void* m : memory)
        free(m);

    if (!recorded.empty())
        WriteWav(recorded, rate, channels);
    Notice = recorded.empty() ? kNoticeFailed : kNoticeDone;
}

void MicProbe::Reopen()
{
    const u64 t = NowUS();
    const Result rc = audinInitialize();
    const double openMS = (NowUS() - t) / 1000.0;
    if (R_FAILED(rc))
    {
        LogPrint("mic: second open: rc 0x%x in %.1f ms\n", rc, openMS);
        return;
    }
    const u64 t2 = NowUS();
    const Result rcStart = audinStartAudioIn();
    const double startMS = (NowUS() - t2) / 1000.0;
    const u64 t3 = NowUS();
    audinStopAudioIn();
    audinExit();
    LogPrint("mic: second open %.1f ms, start rc 0x%x %.1f ms, stop and close %.1f ms\n", openMS, rcStart, startMS,
             (NowUS() - t3) / 1000.0);
}

}

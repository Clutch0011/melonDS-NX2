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

#include "UiSound.h"
#include "UiSoundData.h"

#include <algorithm>
#include <atomic>
#include <math.h>
#include <vector>

namespace Switch2
{
namespace UiSound
{

namespace
{

// The peak of the click at each level, as a fraction of full scale. At
// 10 ms the click holds little energy for its peak, so the peaks are higher
// than a longer sound would need (normal: about as loud as a 60 ms beep of
// peak 0.25, tried first); still below full scale, which the game reaches
// at times.
constexpr float kGains[] = {0.0f, 0.18f, 0.37f, 0.74f};
constexpr int kLevels = sizeof(kGains) / sizeof(kGains[0]);

// The sample stops on a small offset: the last 2 ms fade out, so its end
// does not click.
constexpr double kFadeOut = 0.002;

std::atomic<int> Level {2};
std::atomic<u32> Requests {0}; // Move() calls so far

// Audio thread only.
std::vector<float> Sound; // at SoundRate, peak 1
double SoundRate = 0;
u32 SeenRequests = 0;
size_t Pos = 0;   // in Sound; Sound.size() when none is playing
float Gain = 0;   // of the click that is playing

// The sample at the output rate, by linear interpolation.
void MakeSound(double rate)
{
    constexpr int count = sizeof(kMenuClick) / sizeof(kMenuClick[0]);
    const double step = (double)kMenuClickRate / rate;
    const size_t n = (size_t)((count - 1) / step) + 1;
    Sound.resize(n);
    float peak = 0;
    for (size_t i = 0; i < n; i++)
    {
        const double at = i * step;
        const int j = std::min((int)at, count - 2);
        const double f = at - j;
        Sound[i] = (float)(kMenuClick[j] + (kMenuClick[j + 1] - kMenuClick[j]) * f);
        peak = std::max(peak, fabsf(Sound[i]));
    }
    const size_t fade = std::min(n, (size_t)(rate * kFadeOut));
    for (size_t i = 0; i < n; i++)
    {
        Sound[i] /= peak;
        if (i >= n - fade)
            Sound[i] *= (float)(n - i) / (fade + 1);
    }
    SoundRate = rate;
    Pos = n;
}

}

void SetLevel(int level)
{
    Level.store(std::clamp(level, 0, kLevels - 1), std::memory_order_relaxed);
}

void Click()
{
    if (Level.load(std::memory_order_relaxed) > 0)
        Requests.fetch_add(1, std::memory_order_release);
}

void Mix(s16* stereo, int frames, double rate)
{
    if (rate != SoundRate)
        MakeSound(rate);
    const u32 requests = Requests.load(std::memory_order_acquire);
    if (requests != SeenRequests)
    {
        SeenRequests = requests;
        Pos = 0;
        Gain = kGains[Level.load(std::memory_order_relaxed)] * 32767.0f;
    }
    for (int i = 0; i < frames && Pos < Sound.size(); i++, Pos++)
    {
        const int add = (int)lrintf(Sound[Pos] * Gain);
        for (int c = 0; c < 2; c++)
        {
            s16& s = stereo[i * 2 + c];
            s = (s16)std::clamp((int)s + add, -32768, 32767);
        }
    }
}

}
}

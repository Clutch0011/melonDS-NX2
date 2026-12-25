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

#include "TouchPointer.h"

#include <algorithm>
#include <math.h>
#include <vector>

namespace Switch2
{

namespace
{

enum Shade { Nothing = -1, Black, White };

// What a style has at a point, in units of an arm of the cross from the point
// that is touched, as the player sees it (x to the right, y down). The dark
// edges are below the white parts.
int ShadeAt(TouchPointer::Style style, float x, float y)
{
    constexpr float kEdge = 0.12f;
    auto box = [&](float halfW, float halfH) { return fabsf(x) <= halfW && fabsf(y) <= halfH; };
    auto cross = [&](float arm, float half) { return box(half, arm) || box(arm, half); };
    switch (style)
    {
    case TouchPointer::Invert:
        // Both bars turn the colors round: twice, and so not at all, in the
        // middle, where the point that is touched stays visible.
        return box(0.2f, 1) != box(1, 0.2f) ? White : Nothing;
    case TouchPointer::Cross:
        return cross(1, 0.2f) ? White : cross(1 + kEdge, 0.2f + kEdge) ? Black : Nothing;
    case TouchPointer::Ring:
    {
        const float r = hypotf(x, y);
        auto ring = [&](float outer, float inner) { return r <= outer && r >= inner; };
        if (box(0.14f, 0.14f) || ring(1, 0.7f))
            return White;
        return box(0.14f + kEdge, 0.14f + kEdge) || ring(1 + kEdge, 0.7f - kEdge) ? Black : Nothing;
    }
    case TouchPointer::Arrow:
    {
        // Tip, lower left, notch, right; grown about a point inside for the
        // edge. Two triangles from the tip.
        auto arrow = [&](float grow) {
            static const float kX[] = {0, 0, 0.5f, 1.25f}, kY[] = {0, 1.75f, 1.3f, 1.25f};
            float px[4], py[4];
            for (int i = 0; i < 4; i++)
            {
                px[i] = 0.4f + (kX[i] - 0.4f) * grow;
                py[i] = 1.f + (kY[i] - 1.f) * grow;
            }
            // Which side of the line from a to b the point is on.
            auto side = [&](int a, int b) {
                return (px[b] - px[a]) * (y - py[a]) - (py[b] - py[a]) * (x - px[a]) <= 0;
            };
            return (side(0, 1) && side(1, 2) && side(2, 0)) || (side(0, 2) && side(2, 3) && side(3, 0));
        };
        return arrow(1) ? White : arrow(1.3f) ? Black : Nothing;
    }
    case TouchPointer::Crosshair:
    {
        // Open in the middle; each arm white near it and black further out.
        const float along = std::max(fabsf(x), fabsf(y)), off = std::min(fabsf(x), fabsf(y));
        if (box(0.1f, 0.1f) || (off <= 0.16f && along >= 0.3f && along <= 0.8f))
            return White;
        return off <= 0.16f && along > 0.8f && along <= 1.3f ? Black : Nothing;
    }
    }
    return Nothing;
}

constexpr float kReach = 2; // units from the middle that every style fits in

}

void TouchPointer::SetLook(int speed, int style, int size)
{
    Travel = kTravel[std::clamp(speed, 0, (int)std::size(kTravel) - 1)];
    Look = (Style)std::clamp(style, 0, (int)Crosshair);
    Size = kSizes[std::clamp(size, 0, (int)std::size(kSizes) - 1)];
}

void TouchPointer::Reset()
{
    X = 128;
    Y = 96;
    Shown = Pressed = false;
}

void TouchPointer::Update(float stickX, float stickY, bool press, bool finger, const float* screen, u64 nowUS)
{
    // A frame that took long does not throw the pointer across the screen.
    const float dt = std::min<u64>(nowUS - LastUpdate, 50000) * 1e-6f;
    LastUpdate = nowUS;
    Pressed = false;
    if (finger || !screen)
    {
        Shown = false;
        return;
    }

    const float tilt = hypotf(stickX, stickY);
    const bool moves = tilt > kDeadZone;
    if (moves)
    {
        const float t = std::min((tilt - kDeadZone) / (1 - kDeadZone), 1.f);
        // The way on the Switch's screen, then the same on the DS's, which can
        // be turned or stretched there.
        const float width = hypotf(screen[0], screen[1]) * 256;
        const float step = t * t / Travel * dt * width / tilt;
        const float dx = stickX * step, dy = stickY * step;
        const float det = screen[0] * screen[3] - screen[2] * screen[1];
        X = std::clamp(X + (screen[3] * dx - screen[2] * dy) / det, 0.5f, 255.5f);
        Y = std::clamp(Y + (screen[0] * dy - screen[1] * dx) / det, 0.5f, 191.5f);
    }
    if (moves || press)
    {
        if (!Shown)
            Armed = !press;
        Shown = true;
        LastUsed = nowUS;
    }
    if (!press)
        Armed = true;
    if (Shown && nowUS - LastUsed > kShownUS)
        Shown = false;
    Pressed = Shown && press && Armed;
}

bool TouchPointer::Touching(int& x, int& y) const
{
    if (!Pressed)
        return false;
    x = (int)X;
    y = (int)Y;
    return true;
}

UiTexture TouchPointer::MakeImage(Style style, float unit, int& side)
{
    constexpr int kSamples = 4; // of a pixel, each way
    const int half = (int)ceilf(unit * kReach);
    side = half * 2;
    std::vector<u8> pixels(side * side * 4);
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++)
        {
            int white = 0, black = 0;
            for (int s = 0; s < kSamples * kSamples; s++)
            {
                const float px = x - half + (s % kSamples + 0.5f) / kSamples;
                const float py = y - half + (s / kSamples + 0.5f) / kSamples;
                const int shade = ShadeAt(style, px / unit, py / unit);
                white += shade == White;
                black += shade == Black;
            }
            constexpr int kAll = kSamples * kSamples;
            u8* p = &pixels[(y * side + x) * 4];
            // Inverting, white is how far the colors are turned round
            // (UiRender::SetInvert).
            const int of = style == Invert ? kAll : std::max(white + black, 1);
            p[0] = p[1] = p[2] = (u8)(white * 255 / of);
            p[3] = (u8)((white + black) * 255 / kAll);
        }
    return UiRender::CreateTexture(side, side, pixels.data(), true);
}

void TouchPointer::Draw(UiRender& ui, const float* screen)
{
    if (!Shown || !screen)
        return;

    // An arm of the cross is a 60th of the picture's height.
    const float unit = hypotf(screen[2], screen[3]) * 192 / 60 * Size;
    if (!Image.Id || ImageStyle != Look || ImageUnit != unit)
    {
        UiRender::DeleteTexture(Image);
        Image = MakeImage(Look, unit, ImageSide);
        ImageStyle = Look;
        ImageUnit = unit;
    }

    // On whole pixels.
    const float x = roundf(screen[0] * X + screen[2] * Y + screen[4]) - ImageSide / 2;
    const float y = roundf(screen[1] * X + screen[3] * Y + screen[5]) - ImageSide / 2;
    const float s = ui.Scale();
    if (Look == Invert)
        ui.SetInvert(true);
    ui.Image(Image, x / s, y / s, ImageSide / s, ImageSide / s);
    if (Look == Invert)
        ui.SetInvert(false);
}

}

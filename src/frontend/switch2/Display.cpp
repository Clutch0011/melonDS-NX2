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

#include "Display.h"

#include <algorithm>

namespace Switch2
{

DisplaySettings DisplayFrom(const SettingValues& v, int autoTurn)
{
    auto get = [&](SettingId id) { return v[(size_t)id]; };
    constexpr float kWide = (16.f / 9.f) / (4.f / 3.f);
    DisplaySettings d;
    static const ScreenLayoutType kLayouts[] = {screenLayout_Natural, screenLayout_Horizontal, screenLayout_Hybrid};
    d.Turn = get(SettingId::AutoRotate) ? autoTurn : QuarterTurns(get(SettingId::SwitchPosition));
    d.Layout = kLayouts[std::clamp(get(SettingId::ScreenLayout), 0, 2)];
    d.Sizing = (ScreenSizing)get(SettingId::ScreenSizing);
    d.Rotation = (ScreenRotation)QuarterTurns(get(SettingId::GameRotation));
    d.Gap = ScreenGapPixels(get(SettingId::ScreenGap));
    d.Swap = get(SettingId::ScreenSwap) != 0;
    d.AspectTop = get(SettingId::AspectTop) == kAspect16x9 ? kWide : 1.f;
    d.AspectBottom = get(SettingId::AspectBottom) == kAspect16x9 ? kWide : 1.f;
    d.Integer = get(SettingId::IntegerScaling) != 0;
    d.Linear = get(SettingId::Filtering) == kFilterLinear;
    return d;
}

void SwappedSizing::Press(DisplaySettings& display, ScreenSizing autoSizing)
{
    if (!On)
        Set = display.Sizing;
    On = true;
    switch (display.Sizing)
    {
    case screenSizing_Even: Now = autoSizing == screenSizing_Even ? screenSizing_EmphTop : autoSizing; break;
    case screenSizing_EmphTop: Now = screenSizing_EmphBot; break;
    case screenSizing_EmphBot: Now = screenSizing_EmphTop; break;
    case screenSizing_Auto: Now = autoSizing == screenSizing_EmphBot ? screenSizing_EmphTop : screenSizing_EmphBot; break;
    case screenSizing_TopOnly: Now = screenSizing_BotOnly; break;
    case screenSizing_BotOnly: Now = screenSizing_TopOnly; break;
    default: Now = display.Sizing; break;
    }
    display.Sizing = Now;
}

void SwappedSizing::Apply(DisplaySettings& display)
{
    if (On && display.Sizing != Set)
        On = false;
    if (On)
        display.Sizing = Now;
}

void SetupLayout(ScreenLayout& layout, const DisplaySettings& display, const View& view, ScreenSizing autoSizing)
{
    // The gap is set for the 720p screen: scaled with the surface.
    const int gap = display.Gap * view.SurfaceHeight / 720;
    const ScreenSizing sizing = display.Sizing == screenSizing_Auto ? autoSizing : display.Sizing;
    // Side by side and hybrid are for pictures that are wide on a wide view
    // (or tall on a tall one). Otherwise both screens are larger stacked: in
    // portrait at 1080p, 1080x810 each against 540x405 side by side and
    // 720x540 for the large one of hybrid. GameMenu::DisplayLocked tells so.
    ScreenLayoutType type = display.Layout;
    if (view.Tall() != (display.Rotation % 2 == 1))
        type = screenLayout_Natural;
    layout.Setup(view.Width(), view.Height(), type, display.Rotation, sizing, gap, display.Integer, display.Swap,
                 display.AspectTop, display.AspectBottom);
}

}

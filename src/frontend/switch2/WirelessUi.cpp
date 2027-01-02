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

#include "WirelessUi.h"

#include "Config.h"
#include "Emulator.h"
#include "Lang.h"
#include "Theme.h"
#include "UiFont.h"
#include "UiIcons.h"
#include "UiRender.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>

namespace Switch2
{

namespace
{

constexpr float kRowH = 64;
constexpr float kRowStep = 72;
constexpr float kValueW = 260; // of a row whose value has arrows
constexpr u64 kUp = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr u64 kDown = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr u64 kLeft = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr u64 kRight = HidNpadButton_Right | HidNpadButton_StickLRight;

std::string IpText(u32 ipNetOrder)
{
    const u8* b = reinterpret_cast<const u8*>(&ipNetOrder);
    char s[16];
    snprintf(s, sizeof(s), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return s;
}

bool ParseIp(const std::string& text, u8 out[4])
{
    unsigned a, b, c, d;
    char end;
    if (sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &end) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return false;
    out[0] = (u8)a;
    out[1] = (u8)b;
    out[2] = (u8)c;
    out[3] = (u8)d;
    return true;
}

const char* KindName(Network::RoomKind kind)
{
    return kind == Network::RoomKind::Fast ? "Fast room" : "PC-compatible room";
}

const char* StateName(Network::PlayerState state)
{
    switch (state)
    {
    case Network::PlayerState::Host: return "Host";
    case Network::PlayerState::Client: return "Player";
    case Network::PlayerState::Connecting: return "Connecting";
    default: return "Disconnected";
    }
}

}

WirelessUi::WirelessUi(UiFont& font, Config& config) : Font(font), Cfg(config) {}

std::string WirelessUi::PlayerName() const
{
    // The name the DS has too (Emulator's PrepareFirmware), unless config.ini
    // gives another.
    std::string name = Cfg.Extra("wifi.player_name");
    if (name.empty())
        name = Cfg.UserText(Config::UserTextId::Name);
    if (name.empty())
        name = Emulator::FirmwareNickname();
    if (name.empty())
        name = "Switch 2";
    return name;
}

void WirelessUi::Show()
{
    Name = PlayerName();
    HostKind = Cfg.Extra("wifi.room") == "pc" ? Network::RoomKind::PC : Network::RoomKind::Fast;
    LocalIp = Network::QueryLocalIp();
    // The address to join: the last one, else this network's .1.
    if (!ParseIp(Cfg.Extra("wifi.last_address"), Address) && LocalIp)
    {
        memcpy(Address, &LocalIp, 3);
        Address[3] = 1;
    }
    if (Network::InSession())
    {
        Current = Mode::Session;
        Selected = 0;
    }
    else if (Current == Mode::Session)
    {
        Current = Mode::Menu;
        Selected = 0;
    }
}

void WirelessUi::Hide()
{
    // Looking only while the page is open; a session goes on.
    Network::StopBrowsing();
    if (Current != Mode::Session)
    {
        Current = Mode::Menu;
        Selected = 0;
    }
}

std::string WirelessUi::TakeMessage()
{
    std::string m;
    m.swap(Message);
    return m;
}

void WirelessUi::Refresh()
{
    if (Current == Mode::Session && !Network::InSession())
    {
        Current = Mode::Menu;
        Selected = 0;
    }
    if (Current == Mode::Browse)
        Games = Network::FoundGames();
    Selected = std::clamp(Selected, 0, std::max(0, RowCount() - 1));
}

int WirelessUi::MenuState() const
{
    u32 state = (u32)Current;
    for (const int part : {Selected, (int)HostKind, HostPlayers, AddressPart, (int)Address[0], (int)Address[1],
                           (int)Address[2], (int)Address[3]})
        state = state * 257 + (u32)part;
    return (int)state;
}

int WirelessUi::RowCount() const
{
    switch (Current)
    {
    case Mode::Menu: return 3;
    case Mode::Host: return 2;
    case Mode::Browse: return (int)Games.size() + 1;
    case Mode::Session: return 1;
    default: return 0;
    }
}

void WirelessUi::OpenAddress(Mode back)
{
    AddressBack = back;
    AddressPart = 3; // on the same network the others are often right
    Current = Mode::Address;
}

// The Host screen's rows: the kind of room, the number of players.
void WirelessUi::ChangeHost(int by)
{
    if (Selected == 0)
        HostKind = by < 0 ? Network::RoomKind::Fast : Network::RoomKind::PC;
    else
        HostPlayers = std::clamp(HostPlayers + by, 2, 16);
}

void WirelessUi::StartJoin(const std::string& address, Mode back, Network::RoomKind kind)
{
    JoinTarget = address;
    JoinKind = kind;
    JoinBack = back;
    Current = Mode::Connecting;
    ConnectingShown = false;
}

void WirelessUi::Activate()
{
    switch (Current)
    {
    case Mode::Menu:
        if (Selected == 0)
            Current = Mode::Host; // on its first row
        else if (Selected == 1)
        {
            if (Network::StartBrowsing())
            {
                Games.clear();
                Current = Mode::Browse;
                Selected = 0;
            }
            else
                Message = T("Could not look for games");
        }
        else
            OpenAddress(Mode::Menu);
        break;
    case Mode::Host:
        if (Network::HostSession(Name, HostPlayers, HostKind))
        {
            Cfg.SetExtra("wifi.room", HostKind == Network::RoomKind::PC ? "pc" : "fast");
            Cfg.Save();
            Current = Mode::Session;
            Selected = 0;
        }
        else
            Message = T("Could not host a game");
        break;
    case Mode::Browse:
        if (Selected < (int)Games.size())
            StartJoin(IpText(Games[Selected].Ip), Mode::Browse, Games[Selected].Kind);
        else
            OpenAddress(Mode::Browse);
        break;
    case Mode::Address:
        StartJoin(IpText(Address[0] | (Address[1] << 8) | (Address[2] << 16) | ((u32)Address[3] << 24)),
                  Mode::Address, HostKind);
        break;
    case Mode::Session:
        Network::LeaveSession();
        Current = Mode::Menu;
        Selected = 0;
        break;
    default:
        break;
    }
}

void WirelessUi::Back()
{
    switch (Current)
    {
    case Mode::Host:
        Current = Mode::Menu;
        Selected = 0;
        break;
    case Mode::Browse:
        Network::StopBrowsing();
        Current = Mode::Menu;
        Selected = 1;
        break;
    case Mode::Address:
        Current = AddressBack;
        Selected = AddressBack == Mode::Menu ? 2 : (int)Games.size();
        break;
    default:
        break;
    }
}

bool WirelessUi::Update(u64 down, u64 nav, bool tall)
{
    Refresh();

    if (Current == Mode::Connecting)
    {
        // Upstream's StartClient waits for the host (up to 5 s): once the
        // "Connecting" frame is on the screen.
        if (ConnectingShown)
        {
            ConnectingShown = false;
            if (Network::JoinSession(Name, JoinTarget, JoinKind))
            {
                Cfg.SetExtra("wifi.last_address", JoinTarget);
                Cfg.Save();
                Current = Mode::Session;
                Selected = 0;
            }
            else
            {
                Message = TF("Could not connect to %s", JoinTarget.c_str());
                Current = JoinBack;
                if (JoinBack == Mode::Browse)
                    Network::StartBrowsing();
            }
        }
        return false;
    }

    if (Current == Mode::Address)
    {
        u8& part = Address[AddressPart];
        if (nav & kUp)
            part++;
        else if (nav & kDown)
            part--;
        else if (nav & HidNpadButton_R)
            part += 10;
        else if (nav & HidNpadButton_L)
            part -= 10;
        if (down & kLeft)
            AddressPart = std::max(0, AddressPart - 1);
        else if (down & kRight)
            AddressPart = std::min(3, AddressPart + 1);
        if (down & HidNpadButton_A)
            Activate();
        else if (down & HidNpadButton_B)
            Back();
        return false;
    }

    if (Current == Mode::Host)
    {
        if (nav & kUp)
            Selected = 0;
        else if (nav & kDown)
            Selected = 1;
        else if (down & kLeft)
            ChangeHost(-1);
        else if (down & kRight)
            ChangeHost(1);
        if (down & HidNpadButton_A)
            Activate();
        else if (down & HidNpadButton_B)
            Back();
        return false;
    }

    // To the pages as from the library's lists: left, in portrait sideways or
    // down from the last row (pressed there, not held since).
    const int last = std::max(0, RowCount() - 1);
    if (tall ? down & (kLeft | kRight) || (down & kDown && Selected >= last) : (down & kLeft) != 0)
        return true;
    if (nav & kUp)
        Selected = std::max(0, Selected - 1);
    else if (nav & kDown)
        Selected = std::min(last, Selected + 1);
    if (down & HidNpadButton_A)
        Activate();
    else if (down & HidNpadButton_B)
    {
        if (Current == Mode::Menu || Current == Mode::Session)
            return true;
        Back();
    }
    return false;
}

void WirelessUi::Tap(float x, float y, bool focused)
{
    for (const Target& t : Targets)
    {
        const Area& r = t.Box;
        if (x < r.X || x >= r.X + r.W || y < r.Y || y >= r.Y + r.H)
            continue;
        if (Current == Mode::Address)
            AddressPart = t.Index;
        else if (Current == Mode::Host)
        {
            // The arrows beside the value; the footer's button starts it.
            Selected = t.Index;
            const float more = r.X + r.W - kValueW / 2;
            if (x >= more)
                ChangeHost(1);
            else if (x >= more - kValueW / 2)
                ChangeHost(-1);
        }
        else if (focused && t.Index == Selected)
            Activate();
        else
            Selected = t.Index;
        return;
    }
}

void WirelessUi::Hints(const std::function<void(const char*, const char*, u64)>& add) const
{
    switch (Current)
    {
    case Mode::Menu:
        add("A", "Select", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        break;
    case Mode::Host:
        add("A", "Host a game", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        break;
    case Mode::Browse:
        add("A", Selected < (int)Games.size() ? "Join" : "Select", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        break;
    case Mode::Address:
        add("A", "Join", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        break;
    case Mode::Session:
        add("A", "Leave", HidNpadButton_A);
        add("B", "Back", HidNpadButton_B);
        break;
    default:
        break;
    }
}

std::string WirelessUi::Status() const
{
    if (Network::InSession())
        return TF("%d of %d players", (int)Network::Players().size(), Network::MaxPlayers());
    if (Current == Mode::Browse)
        return T("Looking for games\xE2\x80\xA6");
    return "";
}

void WirelessUi::Render(UiRender& ui, const Area& list, float titleY, bool focused)
{
    Refresh();
    const Palette& c = Theme::Colors();
    Targets.clear();
    const float x = list.X + 28;
    float y = list.Y + 8;

    auto row = [&](int index, const std::string& text, const std::string& sub) {
        const float rx = list.X + 16, rw = list.W - 32;
        if (index == Selected)
        {
            if (focused)
            {
                ui.Rect(rx, y, rw, kRowH, c.Selection, 12);
                ui.Outline(rx - 3, y - 3, rw + 6, kRowH + 6, c.Accent, 15, 3);
            }
            else
                ui.Rect(rx, y, rw, kRowH, c.Active, 12);
        }
        Font.Draw(ui, rx + 20, y + (sub.empty() ? 20 : 10), text.c_str(), 20, c.Ink, FontWeight::Medium, rw - 40);
        if (!sub.empty())
            Font.Draw(ui, rx + 20, y + 38, sub.c_str(), 15, c.Dim, FontWeight::Regular, rw - 40);
        Targets.push_back({{rx, y, rw, kRowH}, index});
        y += kRowStep;
    };
    auto line = [&](const std::string& text, u32 color) {
        Font.Draw(ui, x, y, text.c_str(), 16, color, FontWeight::Regular, list.W - 56);
        y += 28;
    };
    const std::string where = LocalIp ? TF("This console: %s", IpText(LocalIp).c_str())
                                      : std::string(T("Not connected to a network"));

    const char* title = "Wireless";
    HelpTitle.clear();
    HelpText.clear();
    switch (Current)
    {
    case Mode::Menu:
        row(0, T("Host a game"), "");
        row(1, T("Join a game"), "");
        row(2, T("Join by IP address"), "");
        y += 8;
        line(TF("Name: %s", Name.c_str()), c.Dim);
        line(where, LocalIp ? c.Dim : c.Warn);
        if (Selected == 0)
        {
            HelpTitle = T("Host a game");
            HelpText = T("Other consoles join this one's game: melonDS 1.1 on a PC or another Switch on the same "
                         "network. Then everyone starts the same game and uses its wireless menu.");
        }
        else if (Selected == 1)
        {
            HelpTitle = T("Join a game");
            HelpText = T("Lists the games hosted on this network.");
        }
        else
        {
            HelpTitle = T("Join by IP address");
            HelpText = T("For a game the list does not show, as on networks that block broadcasts.");
        }
        break;

    case Mode::Host:
    {
        title = "Host a game";
        auto value = [&](const char* text, bool less, bool more) {
            const Area& r = Targets.back().Box;
            const float middle = r.Y + r.H / 2, vx = r.X + r.W - kValueW / 2, arrow = kValueW / 2 - 18;
            Font.DrawCentered(ui, vx - arrow, middle, UiIcons::ArrowLeft, 20, less ? c.Accent : c.Faint);
            Font.DrawCentered(ui, vx + arrow, middle, UiIcons::ArrowRight, 20, more ? c.Accent : c.Faint);
            Font.Draw(ui, vx - Font.Measure(text, 18, FontWeight::Medium) / 2, r.Y + 21, text, 18, c.Ink,
                      FontWeight::Medium);
        };
        const bool fast = HostKind == Network::RoomKind::Fast;
        row(0, T("Room"), "");
        value(T(KindName(HostKind)), !fast, fast);
        row(1, T("Players"), "");
        value(std::to_string(HostPlayers).c_str(), HostPlayers > 2, HostPlayers < 16);
        y += 8;
        line(TF("Name: %s", Name.c_str()), c.Dim);
        line(where, LocalIp ? c.Dim : c.Warn);
        if (Selected == 1)
        {
            HelpTitle = T("Players");
            HelpText = T("How many consoles may take part, this one included. Left and right change it.");
        }
        else
        {
            HelpTitle = T(KindName(HostKind));
            HelpText = fast ? T("For Switches with this app. The game does not wait for every reply, so it keeps its "
                                "speed. Games run as on a DS, and DS Download Play does not work. If a game finds "
                                "nobody here, use a PC-compatible room.")
                            : T("melonDS 1.1 on a PC can join this one too. The game waits for the reply to every "
                                "wireless packet, which can slow it down, the more so on a slow network. Start the games once "
                                "everyone is in the room.");
        }
        break;
    }

    case Mode::Browse:
    {
        title = "Join a game";
        if (Games.empty())
        {
            line(T("Looking for games\xE2\x80\xA6"), c.Dim);
            y += 8;
        }
        // As many as there is room for, the selected one among them.
        const int fit = std::max(1, (int)((list.Y + list.H - y) / kRowStep) - 1);
        const int first = std::max(0, std::min(Selected, (int)Games.size() - 1) - fit + 1);
        for (int i = first; i < std::min((int)Games.size(), first + fit); i++)
        {
            const Network::FoundGame& g = Games[i];
            std::string sub = std::string(T(KindName(g.Kind))) + " \xC2\xB7 " +
                              TF("%d of %d players", g.Players, g.MaxPlayers) + " \xC2\xB7 " + IpText(g.Ip);
            if (g.Playing)
                sub += std::string(" \xC2\xB7 ") + T("playing");
            row(i, g.Name, sub);
        }
        row((int)Games.size(), T("Join by IP address"), "");
        if (Selected < (int)Games.size())
        {
            HelpTitle = Games[Selected].Name;
            HelpText = std::string(T(KindName(Games[Selected].Kind))) + "\n" +
                       TF("%d of %d players", Games[Selected].Players, Games[Selected].MaxPlayers) + "\n" +
                       IpText(Games[Selected].Ip);
        }
        else
        {
            HelpTitle = T("Join by IP address");
            HelpText = T("For a game the list does not show, as on networks that block broadcasts.");
        }
        if (Games.empty())
            HelpText += std::string("\n\n") +
                        T("On a PC: melonDS 1.1, Multiplayer > Host LAN game, on the same network.");
        break;
    }

    case Mode::Address:
    {
        title = "Join by IP address";
        const float bw = 92, bh = 64, gap = 26;
        float bx = x;
        for (int i = 0; i < 4; i++)
        {
            const bool sel = i == AddressPart;
            Targets.push_back({{bx, y, bw, bh}, i});
            ui.Rect(bx, y, bw, bh, sel ? c.Selection : c.Active, 12);
            if (sel && focused)
                ui.Outline(bx - 3, y - 3, bw + 6, bh + 6, c.Accent, 15, 3);
            char part[4];
            snprintf(part, sizeof(part), "%u", Address[i]);
            const float pw = Font.Measure(part, 26, FontWeight::Medium);
            Font.Draw(ui, bx + (bw - pw) / 2, y + 16, part, 26, sel ? c.Accent : c.Ink, FontWeight::Medium);
            if (i < 3)
                Font.Draw(ui, bx + bw + 9, y + 20, ".", 26, c.Dim, FontWeight::Medium);
            bx += bw + gap;
        }
        y += bh + 24;
        line(where, LocalIp ? c.Dim : c.Warn);
        HelpTitle = T("Join by IP address");
        HelpText = T("Up and down change the number (L and R by ten); left and right move between its four parts.");
        break;
    }

    case Mode::Connecting:
        title = "Join a game";
        line(TF("Connecting to %s\xE2\x80\xA6", JoinTarget.c_str()), c.Ink);
        ConnectingShown = true;
        break;

    case Mode::Session:
    {
        const bool host = Network::IsHost(), fast = Network::InFastSession();
        title = host ? "Hosting a game" : "Joined a game";
        const std::vector<Network::SessionPlayer> players = Network::Players();
        line(std::string(T(KindName(fast ? Network::RoomKind::Fast : Network::RoomKind::PC))) + " \xC2\xB7 " +
                 TF("%d of %d players", (int)players.size(), Network::MaxPlayers()), c.Dim);
        // Closer together where the button below would not fit otherwise.
        const float step = std::min(32.f, (list.Y + list.H - 12 - kRowH - y) / std::max<size_t>(1, players.size()));
        for (const Network::SessionPlayer& p : players)
        {
            std::string text = p.Name;
            if (p.Local)
                text += std::string(" ") + T("(you)");
            Font.Draw(ui, x, y, text.c_str(), 18, c.Ink, FontWeight::Medium, list.W - 260);
            std::string state = T(StateName(p.State));
            if (!p.Local && (p.State == Network::PlayerState::Host || p.State == Network::PlayerState::Client))
            {
                char ping[16];
                snprintf(ping, sizeof(ping), " \xC2\xB7 %u ms", p.PingMS);
                state += ping;
            }
            const float sw = Font.Measure(state.c_str(), 16);
            Font.Draw(ui, list.X + list.W - 28 - sw, y + 2, state.c_str(), 16,
                      p.State == Network::PlayerState::Disconnected ? c.Warn : c.Dim);
            y += step;
        }
        y += 8;
        row(0, T("Leave the session"), "");
        HelpTitle = T(title);
        HelpText = fast ? T("Now start the same game on every console and use its wireless menu (local trades, "
                            "battles or races). Games run as on a DS here, and DS Download Play does not work.")
                        : T("Now start the same game on every console and use its wireless menu (DS Download Play, "
                            "local trades, battles or races).");
        if (host && LocalIp)
            HelpText += std::string("\n\n") +
                        TF("Others can also join by this console's address: %s", IpText(LocalIp).c_str());
        break;
    }
    }

    Font.Draw(ui, x, titleY, T(title), 24, c.Ink, FontWeight::Medium);
}

}

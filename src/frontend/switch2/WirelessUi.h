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

#ifndef SWITCH2_WIRELESSUI_H
#define SWITCH2_WIRELESSUI_H

#include <functional>
#include <string>
#include <vector>

#include <switch.h>

#include "Network.h"

namespace Switch2
{

class Config;
class UiFont;
class UiRender;

// The library's Wireless page: hosting a LAN game, joining one from the list
// or by its address, and the session's players. As in the Qt frontend,
// everyone joins the session first, then each console starts the same game
// and uses the game's wireless menu.
class WirelessUi
{
public:
    struct Area
    {
        float X, Y, W, H;
    };

    WirelessUi(UiFont& font, Config& config);

    // When the page is opened or left (the looking stops when it is left;
    // a session goes on).
    void Show();
    void Hide();

    // Buttons while the cursor is in the page; nav holds up, down, L and R
    // with their repeats. tall: the Switch is held in portrait, where the
    // library's pages are below the list, not at its left. True when a button
    // leads back to them.
    bool Update(u64 down, u64 nav, bool tall);
    // A tap in the page; focused: the cursor was in it.
    void Tap(float x, float y, bool focused);
    // On a screen with rows, from which sideways leads to the pages in
    // portrait (on the others it changes a value).
    bool InList() const { return Current == Mode::Menu || Current == Mode::Browse || Current == Mode::Session; }
    // What the buttons change, for the menu sound (Library::MenuState).
    int MenuState() const;

    void Render(UiRender& ui, const Area& list, float titleY, bool focused);
    // The help beside the list (in portrait below it), as of the last Render.
    const std::string& NoteTitle() const { return HelpTitle; }
    const std::string& NoteText() const { return HelpText; }
    // The footer: its button hints, and the text on its left ("" for none).
    void Hints(const std::function<void(const char* key, const char* label, u64 button)>& add) const;
    std::string Status() const;
    // A message for the footer after a failure ("" when none), taken once.
    std::string TakeMessage();

private:
    enum class Mode { Menu, Host, Browse, Address, Connecting, Session };

    // The session's end and the games found, before they are used.
    void Refresh();
    int RowCount() const;
    void Activate();
    void Back();
    void OpenAddress(Mode back);
    void StartJoin(const std::string& address, Mode back, Network::RoomKind kind);
    void ChangeHost(int by);
    std::string PlayerName() const;

    UiFont& Font;
    Config& Cfg;

    Mode Current = Mode::Menu;
    int Selected = 0;
    Network::RoomKind HostKind = Network::RoomKind::Fast; // config wifi.room
    int HostPlayers = 4;
    u8 Address[4] = {192, 168, 0, 1};
    int AddressPart = 3;
    Mode AddressBack = Mode::Menu; // where B leads from the address

    std::string JoinTarget; // while connecting
    Network::RoomKind JoinKind = Network::RoomKind::Fast;
    Mode JoinBack = Mode::Menu;
    bool ConnectingShown = false;

    std::string Name;
    u32 LocalIp = 0;
    std::vector<Network::FoundGame> Games; // while browsing, a frame old
    std::string Message;

    std::string HelpTitle, HelpText;

    struct Target
    {
        Area Box;
        int Index; // a row, or a part of the address
    };
    std::vector<Target> Targets; // set when drawn, for taps
};

}

#endif

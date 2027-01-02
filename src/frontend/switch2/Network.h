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

#ifndef SWITCH2_NETWORK_H
#define SWITCH2_NETWORK_H

#include <array>
#include <string>
#include <vector>

#include <switch.h>

namespace melonDS
{
class Net;
}

namespace Switch2
{

// Wireless play (docs/SWITCH2-WIFI.md): the console's socket service and
// the network sides of the emulated DS, upstream's src/net. Nothing starts
// before something needs it: without wireless play the app runs as before.
namespace Network
{

// The socket service, shared (nxlink, the probe, wireless play): the first
// Acquire starts it, the last Release stops it (hbloader reuses the
// process). Thread-safe. Returns socketInitialize's result (0 when it was
// up); each successful Acquire needs a Release.
Result AcquireSockets(const char* who);
void ReleaseSockets(const char* who);

// Whether it is worth asking a server: false when the Switch has no
// connection at all. An address on a network counts, also when the system
// does not call that the internet: its own check fails where Nintendo's
// servers are blocked. Any thread.
bool MayBeOnline();

// The DS's Wi-Fi traffic to access points (the Net_* calls of Platform),
// one DS: instance 0.
melonDS::Net& DSNet();

// The internet through libslirp behind melonAP, always there as on PC (no
// setting): Platform's Net_SendPacket starts it with the DS's first frame
// through melonAP, so that only games that go online pay for it, and the
// main loop stops it when the game ends. Takes the sockets. EnsureInternet
// returns whether it is on; after a failed start it is not tried again
// before StopInternet. It starts even when the Switch itself is not
// connected (nifm), with a notice. The DS gets the Switch's own address on
// its network: games tell it to players behind the same router, who then
// connect to it directly.
bool EnsureInternet();
// For the USB test link: no internet until the app ends, so that made-up play
// cannot reach a server. Before the game starts.
void BlockInternet();
void StopInternet();
bool InternetOn();

// What the last start has to tell the user, once (the main loop shows it).
enum class InternetNotice
{
    None,
    StartFailed,
    NotConnected,
};
InternetNotice TakeInternetNotice();

// The DS's frames through melonAP while the internet is on (Platform's
// Net_* calls, main thread), with the time each call took; Recv with len 0
// is a check that found nothing. Counted for a log line a second; DHCP,
// DNS, new TCP connections and resets, the other ends of UDP and the
// commands with which games arrange a match are described in the log.
void NoteInternetSend(const u8* frame, int len, u64 us);
void NoteInternetRecv(const u8* frame, int len, u64 us);

// Local multiplayer over the LAN (upstream's LAN, ENet, protocol of melonDS
// 1.1): the MP interface the core's MP_* calls go to, LAN from StartLan to
// StopLan (it takes the sockets), otherwise upstream's dummy. StopLan ends
// a session and the looking first. The calls below start LAN as needed.
bool StartLan();
void StopLan();
bool LanOn();

// The console's IPv4 address (network order, 0 when it is not connected),
// asked of nifm; broadcast gets the subnet's broadcast address.
u32 QueryLocalIp(u32* broadcast = nullptr);

// The two kinds of rooms (docs/wmservice/README.md). PC: the DS's wireless
// frames as they are, with melonDS on PC (1.1); the host waits for every
// reply. Fast: the games' wireless library is played by WMService instead,
// which does not wait; between this app's players and WatermelonDS's, DS
// mode only, and only games whose library it knows.
enum class RoomKind { Fast, PC };

// Looking for games hosted on the network (LAN discovery, UDP 7063).
bool StartBrowsing();
void StopBrowsing();
bool Browsing();
struct FoundGame
{
    u32 Ip; // network order
    std::string Name;
    int Players, MaxPlayers;
    bool Playing;
    RoomKind Kind;
};
std::vector<FoundGame> FoundGames();

// A session: hosting for 2 to 16 players, or joining the game at an IPv4
// address (waits up to 5 s for the host, as upstream's StartClient). A room
// of the other kind than asked for is joined as what it is.
bool HostSession(const std::string& player, int maxPlayers, RoomKind kind);
bool JoinSession(const std::string& player, const std::string& address, RoomKind kind);
void LeaveSession();
bool InSession();
bool InFastSession();
bool IsHost();
enum class PlayerState { Host, Client, Connecting, Disconnected };
struct SessionPlayer
{
    std::string Name;
    PlayerState State;
    bool Local;
    u32 PingMS;
};
std::vector<SessionPlayer> Players();
int MaxPlayers();

// The main loop, each time: once a second a log line for the internet while
// it is on ("net:") and one for a session ("lan:"), and notes for the screen
// when players join or leave or the host goes.
void Tick();
bool TakeLanNotice(std::string& text);

// Platform's MP_* calls, timed during a session for that log line
// (Skipped: packet checks left out by Platform's limit).
enum class MPCall { Send, Receive, Replies, Skipped };
void NoteMPCall(MPCall call, u64 us, bool incomplete = false);

// At exit: everything above stopped.
void Shutdown();

// MAC addresses as "00:09:BF:12:34:56". NewMac makes one with Nintendo's
// prefix 00:09:BF (the built-in firmware's) and three random bytes, so
// that two consoles never share one.
bool ParseMac(const std::string& text, std::array<u8, 6>& mac);
std::string MacText(const std::array<u8, 6>& mac);
std::array<u8, 6> NewMac();

}

}

#endif

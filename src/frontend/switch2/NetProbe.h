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

#ifndef SWITCH2_NETPROBE_H
#define SWITCH2_NETPROBE_H

#include <atomic>
#include <string>
#include <vector>

#include <switch.h>

namespace Switch2
{

// Phase 0 of the wireless plan (docs/SWITCH2-WIFI.md): measurements only,
// nothing of the emulator. With "debug.net_probe = 1" in config.ini a
// thread looks, once per start, at what wireless play would stand on and
// logs "net:" lines:
//  1. the socket service and nifm (connection, addresses, a request),
//  2. the cost of a non-blocking recvfrom and of poll(0) (the core asks the
//     network about 2000 times a second),
//  3. UDP broadcasts both ways with the PC, on port 7063 like LAN
//     discovery, to 255.255.255.255 and to the subnet's address,
//  4. UDP round trips to the PC: single ones after idling, 1000 at 60 Hz,
//     1000 at 500 Hz, then 100 sent and received in two pieces each with
//     sendmsg and recvmsg, as ENet does,
//  5. upstream's network code on the console (Network.h): libslirp starts,
//     is polled and stops; LAN (ENet) starts and lists the melonDS LAN
//     hosts it hears in 5 s (a PC's melonDS hosting shows up here),
//  6. the ldn service (Switch to Switch without a router): result codes,
//  7. then a ping every second until the app closes, for what the HOME
//     menu and sleep do to the sockets.
// Step 5 sets the MP interface and the DS's network driver for a moment:
// it is skipped while a game runs or wireless play is on.
// The PC runs tools/net-echo.ps1 (echoes UDP 7063 and broadcasts on it).
// "debug.net_probe_host = a.b.c.d" names the PC; without it the PC is
// found by broadcast.
class NetProbe
{
public:
    ~NetProbe() { Stop(); }

    bool Start(const std::string& host);
    void Stop();

    // A note for the screen when the probe moves on (main thread only).
    bool TakeNotice(std::string& text);

    // Whether a game runs (main thread): step 5 waits until none does.
    void SetGameRunning(bool running) { GameRunning = running; }

private:
    static void ThreadEntry(void* arg);
    void Run();

    bool Wait(u64 us);
    void LogConnection(const char* when);
    void CallCost();
    void Broadcasts();
    u32 OnePing(int fd, u32 seq, u64 timeoutUS, int& err);
    void Stream(int fd, const char* name, int count, u64 intervalUS);
    void Scatter(int fd);
    void Upstream();
    void ReadEchoes(int fd, const std::vector<u64>& sent, std::vector<u8>& got, std::vector<u32>& rtt);
    void Ldn();
    void KeepAlive();

    Thread Worker = {};
    bool Running = false;
    std::atomic<bool> Quit {false};
    std::atomic<int> Notice {0};
    std::atomic<bool> GameRunning {false};

    std::string HostText;
    u32 Host = 0;          // the PC (network order), 0 while unknown
    u32 Ip = 0, Mask = 0;  // the console's (network order)
};

}

#endif

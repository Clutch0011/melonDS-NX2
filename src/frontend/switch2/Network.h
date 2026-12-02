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

// The DS's Wi-Fi traffic to access points (the Net_* calls of Platform),
// one DS: instance 0.
melonDS::Net& DSNet();

// The internet through libslirp (the DS sees melonAP). Takes the sockets.
bool StartInternet();
void StopInternet();
bool InternetOn();

// Local multiplayer over the LAN (upstream's LAN, ENet): the MP interface
// the core's MP_* calls go to. Takes the sockets. Off: the dummy interface.
bool StartLan();
void StopLan();
bool LanOn();

// At exit: everything above stopped.
void Shutdown();

}

}

#endif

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

#include "Network.h"

#include "Log.h"

#include "MPInterface.h"
#include "Net.h"
#include "Net_Slirp.h"

#include <memory>
#include <stdio.h>

namespace Switch2
{
namespace Network
{

namespace
{

Mutex SocketLock;    // guards SocketUsers
int SocketUsers = 0;

bool Internet = false;
bool Lan = false;

u64 NowUS()
{
    return armTicksToNs(armGetSystemTick()) / 1000;
}

}

Result AcquireSockets(const char* who)
{
    mutexLock(&SocketLock);
    Result rc = 0;
    if (SocketUsers == 0)
    {
        const u64 start = NowUS();
        rc = socketInitializeDefault();
        LogPrint("net: sockets started for %s: rc 0x%x in %.1f ms\n", who, rc, (NowUS() - start) / 1000.0);
    }
    if (R_SUCCEEDED(rc))
        SocketUsers++;
    mutexUnlock(&SocketLock);
    return rc;
}

void ReleaseSockets(const char* who)
{
    mutexLock(&SocketLock);
    if (SocketUsers > 0 && --SocketUsers == 0)
    {
        socketExit();
        LogPrint("net: sockets stopped (last user %s)\n", who);
    }
    mutexUnlock(&SocketLock);
}

melonDS::Net& DSNet()
{
    // Made on first use, not before main: it makes a Platform mutex.
    static melonDS::Net net;
    static bool registered = false;
    if (!registered)
    {
        net.RegisterInstance(0);
        registered = true;
    }
    return net;
}

bool StartInternet()
{
    if (Internet)
        return true;
    if (R_FAILED(AcquireSockets("the internet")))
        return false;
    DSNet().SetDriver(std::make_unique<melonDS::Net_Slirp>([](const u8* data, int len) { DSNet().RXEnqueue(data, len); }));
    Internet = true;
    LogPrint("net: internet on (slirp)\n");
    return true;
}

void StopInternet()
{
    if (!Internet)
        return;
    DSNet().SetDriver(nullptr);
    Internet = false;
    ReleaseSockets("the internet");
    LogPrint("net: internet off\n");
}

bool InternetOn()
{
    return Internet;
}

bool StartLan()
{
    if (Lan)
        return true;
    if (R_FAILED(AcquireSockets("LAN")))
        return false;
    melonDS::MPInterface::Set(melonDS::MPInterface_LAN);
    Lan = true;
    LogPrint("net: LAN interface on\n");
    return true;
}

void StopLan()
{
    if (!Lan)
        return;
    melonDS::MPInterface::Set(melonDS::MPInterface_Dummy);
    Lan = false;
    ReleaseSockets("LAN");
    LogPrint("net: LAN interface off\n");
}

bool LanOn()
{
    return Lan;
}

void Shutdown()
{
    StopLan();
    StopInternet();
}

bool ParseMac(const std::string& text, std::array<u8, 6>& mac)
{
    unsigned b[6];
    char end;
    if (sscanf(text.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x%c", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &end) != 6)
        return false;
    for (int i = 0; i < 6; i++)
        mac[i] = (u8)b[i];
    return true;
}

std::string MacText(const std::array<u8, 6>& mac)
{
    char s[18];
    snprintf(s, sizeof(s), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return s;
}

std::array<u8, 6> NewMac()
{
    std::array<u8, 6> mac = {0x00, 0x09, 0xBF, 0, 0, 0};
    randomGet(&mac[3], 3);
    return mac;
}

}
}

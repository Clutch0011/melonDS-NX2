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

#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <chrono>

#ifdef __WIN32__
    #include <winsock2.h>
    #include <ws2tcpip.h>

    #define socket_t    SOCKET
    #define sockaddr_t  SOCKADDR
    #define sockaddr_in_t  SOCKADDR_IN
#else
    #include <unistd.h>
    #include <netinet/in.h>
    #include <sys/select.h>
    #include <sys/socket.h>

    #define socket_t    int
    #define sockaddr_t  struct sockaddr
    #define sockaddr_in_t  struct sockaddr_in
    #define closesocket close
#endif

#ifndef INVALID_SOCKET
    #define INVALID_SOCKET  (socket_t)-1
#endif

#ifdef __SWITCH__
    #include <switch.h>
#endif

#include "LAN.h"


namespace melonDS
{

const u32 kDiscoveryMagic = 0x444E414C; // LAND
const u32 kLANMagic = 0x504E414C; // LANP
const u32 kPacketMagic = 0x4946494E; // NIFI

const u32 kProtocolVersion = 1;
const u32 kFastProtocolVersion = 6; // WatermelonDS's

const u32 kLocalhost = 0x0100007F;

enum
{
    Chan_Cmd = 0,           // channel 0 -- control commands
    Chan_MP,                // channel 1 -- MP data exchange
};

enum
{
    Cmd_ClientInit = 1,     // 01 -- host->client -- init new client and assign ID
    Cmd_PlayerInfo,         // 02 -- client->host -- send client player info to host
    Cmd_PlayerList,         // 03 -- host->client -- broadcast updated player list
    Cmd_PlayerConnect,      // 04 -- both -- signal connected state (ready to receive MP frames)
    Cmd_PlayerDisconnect,   // 05 -- both -- signal disconnected state (not receiving MP frames)
    Cmd_WMCapability,       // 06 -- both -- fast rooms: this player has WMService
    Cmd_WMData,             // 07 -- both -- fast rooms: a WMService packet
};

// What fast rooms add to Cmd_ClientInit, Cmd_PlayerInfo and Cmd_WMCapability:
// the kind of room, WMService's version, the session.
const int kFastInfoLength = 10;

static void WriteFastInfo(u8* data, u64 session)
{
    data[0] = 1;
    data[1] = WMServiceVersion;
    for (int i = 0; i < 8; i++)
        data[2+i] = (u8)(session >> (i*8));
}

static bool ReadFastInfo(const u8* data, u64& session)
{
    session = 0;
    for (int i = 0; i < 8; i++)
        session |= (u64)data[2+i] << (i*8);
    return data[0] == 1 && data[1] == WMServiceVersion && session != 0;
}

const int kDiscoveryPort = 7063;
const int kLANPort = 7064;


LAN::LAN() noexcept : Inited(false)
{
    DiscoveryMutex = Platform::Mutex_Create();
    PlayersMutex = Platform::Mutex_Create();
    NetLock = Platform::Mutex_Create();
    NetWake = Platform::Semaphore_Create();

    DiscoverySocket = INVALID_SOCKET;
    DiscoveryLastTick = 0;

    Active = false;
    IsHost = false;
    Host = nullptr;
    //Lag = false;

    memset(RemotePeers, 0, sizeof(RemotePeers));
    memset(Players, 0, sizeof(Players));
    NumPlayers = 0;
    MaxPlayers = 0;

    ConnectedBitmask = 0;

    MPRecvTimeout = 25;
    LastHostID = -1;
    LastHostPeer = nullptr;

    FrameCount = 0;

    // TODO make this somewhat nicer
    if (enet_initialize() != 0)
    {
        Platform::Log(Platform::LogLevel::Error, "LAN: failed to initialize enet\n");
        return;
    }

    Platform::Log(Platform::LogLevel::Info, "LAN: enet initialized\n");
    Inited = true;
}

LAN::~LAN() noexcept
{
    EndSession();

    Inited = false;
    enet_deinitialize();

    Platform::Mutex_Free(DiscoveryMutex);
    Platform::Mutex_Free(PlayersMutex);
    Platform::Mutex_Free(NetLock);
    Platform::Semaphore_Free(NetWake);

    Platform::Log(Platform::LogLevel::Info, "LAN: enet deinitialized\n");
}


bool LAN::DiscoveryData::Fast() const
{
    return Version == kFastProtocolVersion;
}

u32 LAN::Protocol() const
{
    return Fast ? kFastProtocolVersion : kProtocolVersion;
}

std::map<u32, LAN::DiscoveryData> LAN::GetDiscoveryList()
{
    Platform::Mutex_Lock(DiscoveryMutex);
    auto ret = DiscoveryList;
    Platform::Mutex_Unlock(DiscoveryMutex);
    return ret;
}

std::vector<LAN::Player> LAN::GetPlayerList()
{
    Platform::Mutex_Lock(PlayersMutex);

    std::vector<Player> ret;
    for (int i = 0; i < 16; i++)
    {
        if (Players[i].Status == Player_None) continue;

        // make a copy of the player entry, fix up the address field
        Player newp = Players[i];
        if (newp.ID == MyPlayer.ID)
        {
            newp.IsLocalPlayer = true;
            newp.Address = kLocalhost;
        }
        else
        {
            newp.IsLocalPlayer = false;
            if (newp.Status == Player_Host)
                newp.Address = HostAddress;
        }

        ret.push_back(newp);
    }

    Platform::Mutex_Unlock(PlayersMutex);
    return ret;
}


bool LAN::StartDiscovery()
{
    if (!Inited) return false;

    int res;

    DiscoverySocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (DiscoverySocket < 0)
    {
        DiscoverySocket = INVALID_SOCKET;
        return false;
    }

    sockaddr_in_t saddr;
    memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(kDiscoveryPort);
    res = bind(DiscoverySocket, (const sockaddr_t*)&saddr, sizeof(saddr));
    if (res < 0)
    {
        closesocket(DiscoverySocket);
        DiscoverySocket = INVALID_SOCKET;
        return false;
    }

    int opt_true = 1;
    res = setsockopt(DiscoverySocket, SOL_SOCKET, SO_BROADCAST, (const char*)&opt_true, sizeof(int));
    if (res < 0)
    {
        closesocket(DiscoverySocket);
        DiscoverySocket = INVALID_SOCKET;
        return false;
    }

    DiscoveryLastTick = (u32)Platform::GetMSCount();
    DiscoveryList.clear();

    Active = true;
    return true;
}

void LAN::EndDiscovery()
{
    if (!Inited) return;

    if (DiscoverySocket != INVALID_SOCKET)
    {
        closesocket(DiscoverySocket);
        DiscoverySocket = INVALID_SOCKET;
    }

    if (!IsHost)
        Active = false;
}

bool LAN::StartHost(const char* playername, int numplayers, bool fast)
{
    if (!Inited) return false;
    if (numplayers > 16) return false;
    if (fast && numplayers < 2) return false;

    ENetAddress addr;
    addr.host = ENET_HOST_ANY;
    addr.port = kLANPort;

    Host = enet_host_create(&addr, 16, 2, 0, 0);
    if (!Host)
    {
        return false;
    }

    Platform::Mutex_Lock(PlayersMutex);

    Player* player = &Players[0];
    memset(player, 0, sizeof(Player));
    player->ID = 0;
    strncpy(player->Name, playername, 31);
    player->Status = Player_Host;
    player->Address = kLocalhost;
    if (fast) player->Port = kLANPort;
    NumPlayers = 1;
    MaxPlayers = numplayers;
    memcpy(&MyPlayer, player, sizeof(Player));

    Platform::Mutex_Unlock(PlayersMutex);

    HostAddress = kLocalhost;
    LastHostID = -1;
    LastHostPeer = nullptr;

    Fast = fast;
    if (Fast)
    {
        WMSession = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() | 1;
        SetTrafficPriority();
    }

    Active = true;
    IsHost = true;

    StartDiscovery();
    if (Fast && !StartNetThread())
    {
        EndSession();
        return false;
    }
    return true;
}

bool LAN::StartClient(const char* playername, const char* host, bool fast)
{
    if (!Inited) return false;

    Host = enet_host_create(nullptr, 16, 2, 0, 0);
    if (!Host)
    {
        return false;
    }

    ENetAddress addr;
    enet_address_set_host(&addr, host);
    addr.port = kLANPort;
    ENetPeer* peer = enet_host_connect(Host, &addr, 2, 0);
    if (!peer)
    {
        enet_host_destroy(Host);
        Host = nullptr;
        return false;
    }

    Platform::Mutex_Lock(PlayersMutex);

    Player* player = &MyPlayer;
    memset(player, 0, sizeof(Player));
    player->ID = 0;
    strncpy(player->Name, playername, 31);
    player->Status = Player_Connecting;
    if (fast) player->Port = Host->address.port;

    Platform::Mutex_Unlock(PlayersMutex);

    Fast = fast;
    OtherKind = false;
    u64 session = 0;
    const int initlen = fast ? 11 + kFastInfoLength : 11;
    const int infolen = fast ? kFastInfoLength : 0;

    ENetEvent event;
    int conn = 0;
    u32 starttick = (u32)Platform::GetMSCount();
    const int conntimeout = 5000;
    for (;;)
    {
        u32 curtick = (u32)Platform::GetMSCount();
        if (curtick < starttick) break;
        int timeout = conntimeout - (int)(curtick - starttick);
        if (timeout < 0) break;
        if (enet_host_service(Host, &event, timeout) > 0)
        {
            if (conn == 0 && event.type == ENET_EVENT_TYPE_CONNECT)
            {
                conn = 1;
            }
            else if (conn == 1 && event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                u8* data = event.packet->data;
                if (event.channelID != Chan_Cmd) continue;
                if (data[0] != Cmd_ClientInit) continue;
                if (event.packet->dataLength < 11) continue;

                u32 magic = data[1] | (data[2] << 8) | (data[3] << 16) | (data[4] << 24);
                u32 version = data[5] | (data[6] << 8) | (data[7] << 16) | (data[8] << 24);
                if (magic != kLANMagic) continue;
                if (version != Protocol())
                {
                    OtherKind = (version == kProtocolVersion) || (version == kFastProtocolVersion);
                    break;
                }
                if (data[10] > 16) continue;
                if (event.packet->dataLength != initlen) continue;
                if (fast)
                {
                    if (!data[9] || data[9] >= data[10]) continue;
                    if (!ReadFastInfo(&data[11], session)) continue;
                }

                MaxPlayers = data[10];

                // send player information
                MyPlayer.ID = data[9];
                u8 cmd[9+kFastInfoLength+sizeof(Player)];
                cmd[0] = Cmd_PlayerInfo;
                cmd[1] = (u8)kLANMagic;
                cmd[2] = (u8)(kLANMagic >> 8);
                cmd[3] = (u8)(kLANMagic >> 16);
                cmd[4] = (u8)(kLANMagic >> 24);
                cmd[5] = (u8)Protocol();
                cmd[6] = (u8)(Protocol() >> 8);
                cmd[7] = (u8)(Protocol() >> 16);
                cmd[8] = (u8)(Protocol() >> 24);
                if (fast) WriteFastInfo(&cmd[9], session);
                memcpy(&cmd[9+infolen], &MyPlayer, sizeof(Player));
                ENetPacket* pkt = enet_packet_create(cmd, 9+infolen+sizeof(Player), ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(event.peer, Chan_Cmd, pkt);

                conn = 2;
                break;
            }
            else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                conn = 0;
                break;
            }
        }
        else
            break;
    }

    if (conn != 2)
    {
        if (OtherKind)
            enet_peer_disconnect_now(peer, 0); // or our place there stays taken
        else
            enet_peer_reset(peer);
        enet_host_destroy(Host);
        Host = nullptr;
        Fast = false;
        return false;
    }

    HostAddress = addr.host;
    LastHostID = -1;
    LastHostPeer = nullptr;
    RemotePeers[0] = peer;
    peer->data = &Players[0];

    if (Fast)
    {
        LetPeerBeSilent(peer);
        WMSession = session;
        SetTrafficPriority();
        NewWMConnection(0);
        SendWMCapability(peer);
    }

    Active = true;
    IsHost = false;
    if (Fast && !StartNetThread())
    {
        EndSession();
        return false;
    }
    return true;
}

void LAN::EndSession()
{
    if (!Active) return;
    StopNetThread(); // all is this thread's again
    if (IsHost) EndDiscovery();

    Active = false;

    while (!RXQueue.empty())
    {
        ENetPacket* packet = RXQueue.front();
        RXQueue.pop();
        enet_packet_destroy(packet);
    }

    for (int i = 0; i < 16; i++)
    {
        if (i == MyPlayer.ID) continue;

        if (RemotePeers[i])
            enet_peer_disconnect(RemotePeers[i], 0);

        RemotePeers[i] = nullptr;
    }

    // what the players sent last (that their games have left) should go out
    if (Fast && Host) enet_host_flush(Host);

    enet_host_destroy(Host);
    Host = nullptr;
    IsHost = false;

    ResetWMService();
    Fast = false;
    WMSession = 0;
    WMCapable = 0;
    WMPeersNow = 0;
}


void LAN::ProcessDiscovery()
{
    if (DiscoverySocket == INVALID_SOCKET)
        return;

    u32 tick = (u32)Platform::GetMSCount();
    if ((tick - DiscoveryLastTick) < 1000)
        return;

    DiscoveryLastTick = tick;

    if (IsHost)
    {
        // advertise this LAN session over the network

        DiscoveryData beacon;
        memset(&beacon, 0, sizeof(beacon));
        beacon.Magic = kDiscoveryMagic;
        beacon.Version = Protocol();
        beacon.Tick = tick;
        snprintf(beacon.SessionName, 64, "%s's game", MyPlayer.Name);
        beacon.NumPlayers = NumPlayers;
        beacon.MaxPlayers = MaxPlayers;
        beacon.Status = 0; // TODO

        sockaddr_in_t saddr;
        memset(&saddr, 0, sizeof(saddr));
        saddr.sin_family = AF_INET;
        saddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        saddr.sin_port = htons(kDiscoveryPort);

        sendto(DiscoverySocket, (const char*)&beacon, sizeof(beacon), 0, (const sockaddr_t*)&saddr, sizeof(saddr));
        if (ExtraBroadcast)
        {
            saddr.sin_addr.s_addr = ExtraBroadcast;
            sendto(DiscoverySocket, (const char*)&beacon, sizeof(beacon), 0, (const sockaddr_t*)&saddr, sizeof(saddr));
        }
    }
    else
    {
        Platform::Mutex_Lock(DiscoveryMutex);

        // listen for LAN sessions

        fd_set fd;
        struct timeval tv;
        for (;;)
        {
            FD_ZERO(&fd); FD_SET(DiscoverySocket, &fd);
            tv.tv_sec = 0; tv.tv_usec = 0;
            if (!select(DiscoverySocket+1, &fd, nullptr, nullptr, &tv))
                break;

            DiscoveryData beacon;
            sockaddr_in_t raddr;
            socklen_t ralen = sizeof(raddr);

            int rlen = recvfrom(DiscoverySocket, (char*)&beacon, sizeof(beacon), 0, (sockaddr_t*)&raddr, &ralen);
            if (rlen < sizeof(beacon)) continue;
            if (beacon.Magic != kDiscoveryMagic) continue;
            if ((beacon.Version != kProtocolVersion) && (beacon.Version != kFastProtocolVersion)) continue;
            if (beacon.MaxPlayers > 16) continue;
            if (beacon.NumPlayers > beacon.MaxPlayers) continue;

            u32 key = ntohl(raddr.sin_addr.s_addr);

            if (DiscoveryList.find(key) != DiscoveryList.end())
            {
                if (beacon.Tick <= DiscoveryList[key].Tick)
                    continue;
            }

            beacon.Magic = tick;
            beacon.SessionName[63] = '\0';
            DiscoveryList[key] = beacon;
        }

        // cleanup: remove hosts that haven't given a sign of life in the last 5 seconds

        std::vector<u32> deletelist;

        for (const auto& [key, data] : DiscoveryList)
        {
            u32 age = tick - data.Magic;
            if (age < 5000) continue;

            deletelist.push_back(key);
        }

        for (const auto& key : deletelist)
        {
            DiscoveryList.erase(key);
        }

        Platform::Mutex_Unlock(DiscoveryMutex);
    }
}

void LAN::HostUpdatePlayerList()
{
    u8 cmd[2+sizeof(Players)];
    cmd[0] = Cmd_PlayerList;
    cmd[1] = (u8)NumPlayers;
    memcpy(&cmd[2], Players, sizeof(Players));
    ENetPacket* pkt = enet_packet_create(cmd, 2+sizeof(Players), ENET_PACKET_FLAG_RELIABLE);
    enet_host_broadcast(Host, Chan_Cmd, pkt);
}

void LAN::ClientUpdatePlayerList()
{
}

void LAN::TellConnected(ENetPeer* peer)
{
    if (!(ConnectedBitmask & (1 << MyPlayer.ID))) return;

    u8 cmd = Cmd_PlayerConnect;
    ENetPacket* pkt = enet_packet_create(&cmd, 1, ENET_PACKET_FLAG_RELIABLE);
    enet_peer_send(peer, Chan_Cmd, pkt);
}

void LAN::ProcessHostEvent(ENetEvent& event)
{
    switch (event.type)
    {
    case ENET_EVENT_TYPE_CONNECT:
        {
            if ((NumPlayers >= MaxPlayers) || (NumPlayers >= 16))
            {
                // game is full, reject connection
                enet_peer_disconnect(event.peer, 0);
                break;
            }

            if (Fast) LetPeerBeSilent(event.peer);

            // client connected; assign player number

            int id;
            for (id = 0; id < 16; id++)
            {
                if (id >= NumPlayers) break;
                if (Players[id].Status == Player_None) break;
            }

            if (id < 16)
            {
                const int len = Fast ? 11 + kFastInfoLength : 11;
                u8 cmd[11+kFastInfoLength];
                cmd[0] = Cmd_ClientInit;
                cmd[1] = (u8)kLANMagic;
                cmd[2] = (u8)(kLANMagic >> 8);
                cmd[3] = (u8)(kLANMagic >> 16);
                cmd[4] = (u8)(kLANMagic >> 24);
                cmd[5] = (u8)Protocol();
                cmd[6] = (u8)(Protocol() >> 8);
                cmd[7] = (u8)(Protocol() >> 16);
                cmd[8] = (u8)(Protocol() >> 24);
                cmd[9] = (u8)id;
                cmd[10] = MaxPlayers;
                if (Fast) WriteFastInfo(&cmd[11], WMSession);
                ENetPacket* pkt = enet_packet_create(cmd, len, ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(event.peer, Chan_Cmd, pkt);

                Platform::Mutex_Lock(PlayersMutex);

                Players[id].ID = id;
                Players[id].Status = Player_Connecting;
                Players[id].Address = event.peer->address.host;
                if (Fast) Players[id].Port = event.peer->address.port;
                event.peer->data = &Players[id];
                NumPlayers++;

                Platform::Mutex_Unlock(PlayersMutex);

                RemotePeers[id] = event.peer;
                NewWMConnection(id);
            }
            else
            {
                // ???
                enet_peer_disconnect(event.peer, 0);
            }
        }
        break;

    case ENET_EVENT_TYPE_DISCONNECT:
        {
            Player* player = (Player*)event.peer->data;
            if (!player) break;

            ConnectedBitmask &= ~(1 << player->ID);

            int id = player->ID;
            RemotePeers[id] = nullptr;
            ForgetWMConnection(id);

            Platform::Mutex_Lock(PlayersMutex);
            player->ID = 0;
            player->Status = Player_None;
            NumPlayers--;
            Platform::Mutex_Unlock(PlayersMutex);

            // broadcast updated player list
            HostUpdatePlayerList();
        }
        break;

    case ENET_EVENT_TYPE_RECEIVE:
        {
            if (event.packet->dataLength < 1) break;

            u8* data = (u8*)event.packet->data;
            switch (data[0])
            {
            case Cmd_PlayerInfo: // client sending player info
                {
                    const int infolen = Fast ? kFastInfoLength : 0;
                    if (event.packet->dataLength != (9+infolen+sizeof(Player))) break;

                    u32 magic = data[1] | (data[2] << 8) | (data[3] << 16) | (data[4] << 24);
                    u32 version = data[5] | (data[6] << 8) | (data[7] << 16) | (data[8] << 24);
                    u64 session = WMSession;
                    if ((magic != kLANMagic) || (version != Protocol()) ||
                        (Fast && (!ReadFastInfo(&data[9], session) || session != WMSession)))
                    {
                        enet_peer_disconnect(event.peer, 0);
                        break;
                    }

                    Player player;
                    memcpy(&player, &data[9+infolen], sizeof(Player));
                    player.Name[31] = '\0';

                    Player* hostside = (Player*)event.peer->data;
                    if (player.ID != hostside->ID)
                    {
                        enet_peer_disconnect(event.peer, 0);
                        break;
                    }

                    Platform::Mutex_Lock(PlayersMutex);

                    player.Status = Player_Client;
                    player.Address = event.peer->address.host;
                    if (Fast) player.Port = event.peer->address.port;
                    memcpy(hostside, &player, sizeof(Player));

                    Platform::Mutex_Unlock(PlayersMutex);

                    // broadcast updated player list
                    HostUpdatePlayerList();
                    TellConnected(event.peer);
                    if (Fast) SendWMCapability(event.peer);
                }
                break;

            case Cmd_PlayerConnect: // player connected
                {
                    if (event.packet->dataLength != 1) break;
                    Player* player = (Player*)event.peer->data;
                    if (!player) break;

                    ConnectedBitmask |= (1 << player->ID);
                }
                break;

            case Cmd_PlayerDisconnect: // player disconnected
                {
                    if (event.packet->dataLength != 1) break;
                    Player* player = (Player*)event.peer->data;
                    if (!player) break;

                    ConnectedBitmask &= ~(1 << player->ID);
                }
                break;
            }

            enet_packet_destroy(event.packet);
        }
        break;
    case ENET_EVENT_TYPE_NONE:
        break;
    }
}

void LAN::ProcessClientEvent(ENetEvent& event)
{
    switch (event.type)
    {
    case ENET_EVENT_TYPE_CONNECT:
        {
            // another client is establishing a direct connection to us

            int playerid = -1;
            for (int i = 0; i < 16; i++)
            {
                Player* player = &Players[i];
                if (i == MyPlayer.ID) continue;
                if (player->Status != Player_Client) continue;

                if (Fast && player->Port != event.peer->address.port) continue;

                if (player->Address == event.peer->address.host)
                {
                    playerid = i;
                    break;
                }
            }

            if (playerid < 0)
            {
                enet_peer_disconnect(event.peer, 0);
                break;
            }

            RemotePeers[playerid] = event.peer;
            event.peer->data = &Players[playerid];
            TellConnected(event.peer);
            if (Fast)
            {
                LetPeerBeSilent(event.peer);
                NewWMConnection(playerid);
                SendWMCapability(event.peer);
            }
        }
        break;

    case ENET_EVENT_TYPE_DISCONNECT:
        {
            Player* player = (Player*)event.peer->data;
            if (!player) break;

            if (Fast && FindPeerID(event.peer) != player->ID) break; // replaced already

            ConnectedBitmask &= ~(1 << player->ID);

            int id = player->ID;
            RemotePeers[id] = nullptr;
            ForgetWMConnection(id);

            Platform::Mutex_Lock(PlayersMutex);
            player->Status = Player_Disconnected;
            Platform::Mutex_Unlock(PlayersMutex);

            ClientUpdatePlayerList();
        }
        break;

    case ENET_EVENT_TYPE_RECEIVE:
        {
            if (event.packet->dataLength < 1) break;

            u8* data = (u8*)event.packet->data;
            switch (data[0])
            {
            case Cmd_PlayerList: // host sending player list
                {
                    if (event.packet->dataLength != (2+sizeof(Players))) break;
                    if (data[1] > 16) break;

                    Player list[16];
                    memcpy(list, &data[2], sizeof(list));
                    if (Fast && !CheckFastPlayerList(event.peer, list)) break;

                    Platform::Mutex_Lock(PlayersMutex);

                    NumPlayers = data[1];
                    memcpy(Players, list, sizeof(Players));
                    for (int i = 0; i < 16; i++)
                    {
                        Players[i].Name[31] = '\0';
                    }

                    Platform::Mutex_Unlock(PlayersMutex);

                    if (Fast) DropReplacedPeers();

                    // establish connections to any new clients
                    for (int i = 0; i < 16; i++)
                    {
                        Player* player = &Players[i];
                        if (i == MyPlayer.ID) continue;
                        if (player->Status != Player_Client) continue;

                        // in fast rooms the one who came later connects
                        if (Fast && i > MyPlayer.ID) continue;

                        if (!RemotePeers[i])
                        {
                            ENetAddress peeraddr;
                            peeraddr.host = player->Address;
                            peeraddr.port = Fast ? player->Port : kLANPort;
                            ENetPeer* peer = enet_host_connect(Host, &peeraddr, 2, 0);
                            if (!peer)
                            {
                                // TODO deal with this
                                continue;
                            }
                            if (Fast)
                            {
                                RemotePeers[i] = peer;
                                peer->data = player;
                                NewWMConnection(i);
                            }
                        }
                    }
                }
                break;

            case Cmd_PlayerConnect: // player connected
                {
                    if (event.packet->dataLength != 1) break;
                    Player* player = (Player*)event.peer->data;
                    if (!player) break;

                    ConnectedBitmask |= (1 << player->ID);
                }
                break;

            case Cmd_PlayerDisconnect: // player disconnected
                {
                    if (event.packet->dataLength != 1) break;
                    Player* player = (Player*)event.peer->data;
                    if (!player) break;

                    ConnectedBitmask &= ~(1 << player->ID);
                }
                break;
            }

            enet_packet_destroy(event.packet);
        }
        break;
    case ENET_EVENT_TYPE_NONE:
        break;
    }
}

void LAN::ProcessEvent(ENetEvent& event)
{
    if (Fast && event.type == ENET_EVENT_TYPE_RECEIVE && event.packet->dataLength > 0 &&
        (event.packet->data[0] == Cmd_WMCapability || event.packet->data[0] == Cmd_WMData))
    {
        ProcessWMEvent(event);
        enet_packet_destroy(event.packet);
        return;
    }

    if (IsHost)
        ProcessHostEvent(event);
    else
        ProcessClientEvent(event);
}

// 0 = per-frame processing of events and eventual misc. frame
// 1 = checking if a misc. frame has arrived
// 2 = waiting for a MP frame
void LAN::ProcessLAN(int type)
{
    if (!Host) return;

    u32 time_last = (u32)Platform::GetMSCount();

    // see if we have queued packets already, get rid of the stale ones
    // any incoming packet should be consumed by the core quickly, so if
    // they've been sitting in the queue for more than one frame's time,
    // we can assume they're stale
    while (!RXQueue.empty())
    {
        ENetPacket* enetpacket = RXQueue.front();
        MPPacketHeader* header = (MPPacketHeader*)&enetpacket->data[0];
        u32 packettime = header->Magic;

        if ((packettime > time_last) || (packettime < (time_last - 16)))
        {
            RXQueue.pop();
            enet_packet_destroy(enetpacket);
        }
        else
        {
            // we got a packet, depending on what the caller wants we might be able to return now
            if (type == 2) return;
            if (type == 1)
            {
                // if looking for a misc. frame, we shouldn't be receiving a MP frame
                if (header->Type == 0)
                    return;

                RXQueue.pop();
                enet_packet_destroy(enetpacket);
            }

            break;
        }
    }

    int timeout = (type == 2) ? MPRecvTimeout : 0;
    time_last = (u32)Platform::GetMSCount();

    ENetEvent event;
    while (enet_host_service(Host, &event, timeout) > 0)
    {
        if (event.type == ENET_EVENT_TYPE_RECEIVE && event.channelID == Chan_MP)
        {
            MPPacketHeader* header = (MPPacketHeader*)&event.packet->data[0];

            bool good = true;
            if (event.packet->dataLength < sizeof(MPPacketHeader))
                good = false;
            else if (header->Magic != 0x4946494E)
                good = false;
            else if (header->SenderID == MyPlayer.ID)
                good = false;

            if (!good)
            {
                enet_packet_destroy(event.packet);
            }
            else
            {
                // mark this packet with the time it was received
                header->Magic = (u32)Platform::GetMSCount();

                event.packet->userData = event.peer;
                RXQueue.push(event.packet);

                // return now -- if we are receiving MP frames, if we keep going
                // we'll consume too many even if we have no timeout set
                return;
            }
        }
        else
        {
            ProcessEvent(event);
        }

        if (type == 2)
        {
            u32 time = (u32)Platform::GetMSCount();
            if (time < time_last) return;
            timeout -= (int)(time - time_last);
            if (timeout <= 0) return;
            time_last = time;
        }
    }
}

void LAN::Process()
{
    if (!Active) return;

    if (NetThread)
    {
        if (!IsHost) ProcessDiscovery();
        return;
    }

    ProcessDiscovery();
    ProcessLAN(0);

    FrameCount++;
    if (FrameCount >= 60)
    {
        FrameCount = 0;
        UpdatePings();
    }
}

void LAN::UpdatePings()
{
    Platform::Mutex_Lock(PlayersMutex);

    for (int i = 0; i < 16; i++)
    {
        if (Players[i].Status == Player_None) continue;
        if (i == MyPlayer.ID) continue;
        if (!RemotePeers[i]) continue;

        Players[i].Ping = RemotePeers[i]->roundTripTime;
    }

    Platform::Mutex_Unlock(PlayersMutex);
}


// ---- fast rooms (WMService) ----
// After WatermelonDS's LAN.cpp, whose rooms understand all of this.

bool LAN::StartNetThread()
{
    Platform::Semaphore_Reset(NetWake);
    NetStop = false;
    NetAsked = false;
    WMPeersNow = WMPeers();
    NetThread = Platform::Thread_Create([this]() { NetLoop(); });
    if (!NetThread) Platform::Log(Platform::LogLevel::Error, "LAN: no thread for the network\n");
    return NetThread != nullptr;
}

void LAN::StopNetThread()
{
    if (!NetThread) return;
    NetStop = true;
    Platform::Semaphore_Post(NetWake);
    Platform::Thread_Wait(NetThread);
    Platform::Thread_Free(NetThread);
    NetThread = nullptr;
    SendQueued(); // the last ones
}

void LAN::LetPeerBeSilent(ENetPeer* peer)
{
    // ENet drops a peer that has not answered for 5 s. A Switch 1 does not get
    // through to the network while it reads a big game (6 s for 512 MB), not
    // even from a thread of its own. Who leaves says so; and a game knows by
    // itself when a player is gone (WMService).
    enet_peer_timeout(peer, 0, 20000, 30000);
}

void LAN::TakeNetTimes(u32& longestcall, u32& longestgap)
{
    longestcall = NetLongestCall.exchange(0);
    longestgap = NetLongestGap.exchange(0);
}

void LAN::NetLoop()
{
#ifdef __SWITCH__
    // Before the emulator's own workers, which can keep a core for
    // milliseconds; threads of one priority do not take turns.
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2B);
#endif
    u64 lastpings = Platform::GetMSCount();
    u64 lastround = Platform::GetUSCount();
    while (!NetStop)
    {
        // It looks for packets every ms, and at once when it is asked to.
        Platform::Semaphore_TryWait(NetWake, 1);
        const u64 start = Platform::GetUSCount();
        if (start - lastround > NetLongestGap) NetLongestGap = (u32)(start - lastround);
        NetAsked = false; // from here on it has to be asked again

        SendQueued();
        if (IsHost) ProcessDiscovery();

        ENetEvent event;
        while (!NetStop && enet_host_service(Host, &event, 0) > 0)
        {
            // Frames of the DS's wireless hardware, whose game does not take
            // part (see SendPacketGeneric): only WatermelonDS sends them here.
            if (event.type == ENET_EVENT_TYPE_RECEIVE && event.channelID == Chan_MP)
                enet_packet_destroy(event.packet);
            else
                ProcessEvent(event);
            WMPeersNow = WMPeers();
        }
        WMPeersNow = WMPeers();
        lastround = Platform::GetUSCount();
        if (lastround - start > NetLongestCall) NetLongestCall = (u32)(lastround - start);

        const u64 now = Platform::GetMSCount();
        if (now - lastpings >= 1000)
        {
            lastpings = now;
            UpdatePings();
        }
    }
}

void LAN::AskNet()
{
    if (!NetAsked.exchange(true))
        Platform::Semaphore_Post(NetWake);
}

void LAN::QueueNetSend(u16 peers, std::vector<u8>&& data)
{
    Platform::Mutex_Lock(NetLock);
    NetSends.push_back({peers, std::move(data)});
    Platform::Mutex_Unlock(NetLock);
    AskNet();
}

// ENet sends them when it is served next.
void LAN::SendQueued()
{
    std::vector<NetSend> sends;
    Platform::Mutex_Lock(NetLock);
    sends.swap(NetSends);
    Platform::Mutex_Unlock(NetLock);

    for (const NetSend& send : sends)
    {
        if (!send.Peers)
        {
            if (send.Data[0] == Cmd_PlayerConnect)
                ConnectedBitmask |= (1 << MyPlayer.ID);
            else
                ConnectedBitmask &= ~(1 << MyPlayer.ID);
            ENetPacket* pkt = enet_packet_create(send.Data.data(), send.Data.size(), ENET_PACKET_FLAG_RELIABLE);
            enet_host_broadcast(Host, Chan_Cmd, pkt);
            continue;
        }

        const u16 peers = send.Peers & WMPeers(); // some may have left
        for (int i = 0; i < 16; i++)
        {
            if (!(peers & (1 << i))) continue;
            ENetPacket* pkt = enet_packet_create(send.Data.data(), send.Data.size(), ENET_PACKET_FLAG_RELIABLE);
            if (pkt && enet_peer_send(RemotePeers[i], Chan_Cmd, pkt) != 0)
                enet_packet_destroy(pkt);
        }
    }
}

// Asks the network to pass these packets on before others (Wi-Fi: voice).
void LAN::SetTrafficPriority()
{
#if defined(IP_TOS) && !defined(__WIN32__)
    const int tos = 0xC0;
    if (setsockopt(Host->socket, IPPROTO_IP, IP_TOS, &tos, sizeof(tos)) < 0)
        Platform::Log(Platform::LogLevel::Warn, "LAN: no traffic priority\n");
#endif
}

void LAN::NewWMConnection(int id)
{
    ForgetWMConnection(id);
    WMConnection[id] = ++WMConnectionCount;
}

void LAN::ForgetWMConnection(int id)
{
    WMCapable &= ~(1 << id);

    // nor what has arrived from the one who has left
    Platform::Mutex_Lock(NetLock);
    WMQueue.erase(std::remove_if(WMQueue.begin(), WMQueue.end(),
        [id](const WMServicePacket& packet) { return packet.SenderID == id; }), WMQueue.end());
    Platform::Mutex_Unlock(NetLock);
}

int LAN::FindPeerID(const ENetPeer* peer) const
{
    for (int i = 0; i < 16; i++)
        if (RemotePeers[i] == peer) return i;
    return -1;
}

void LAN::SendWMCapability(ENetPeer* peer)
{
    u8 cmd[1+kFastInfoLength];
    cmd[0] = Cmd_WMCapability;
    WriteFastInfo(&cmd[1], WMSession);
    ENetPacket* pkt = enet_packet_create(cmd, sizeof(cmd), ENET_PACKET_FLAG_RELIABLE);
    if (enet_peer_send(peer, Chan_Cmd, pkt) != 0)
        enet_packet_destroy(pkt);
}

bool LAN::CheckFastPlayerList(const ENetPeer* from, Player* list) const
{
    if (from != RemotePeers[0]) return false;
    for (int i = 0; i < 16; i++)
    {
        const int status = (int)list[i].Status;
        if (status < Player_None || status > Player_Disconnected) return false;
        if (status != Player_None && (list[i].ID != i || !list[i].Port)) return false;
        list[i].IsLocalPlayer = false;
    }
    return true;
}

// Players who left and whose number somebody else has now.
void LAN::DropReplacedPeers()
{
    for (int i = 1; i < 16; i++)
    {
        ENetPeer* peer = RemotePeers[i];
        if (!peer || i == MyPlayer.ID) continue;
        const Player& player = Players[i];
        if (player.Status == Player_Client && peer->address.host == player.Address &&
            peer->address.port == player.Port) continue;

        ConnectedBitmask &= ~(1 << i);
        ForgetWMConnection(i);
        RemotePeers[i] = nullptr;
        enet_peer_disconnect_now(peer, 0);
    }
}

void LAN::ProcessWMEvent(const ENetEvent& event)
{
    const int id = FindPeerID(event.peer);
    if (event.channelID != Chan_Cmd || id < 0 || id == MyPlayer.ID) return;
    if (Players[id].Status != Player_Client && Players[id].Status != Player_Host) return;

    const u8* data = event.packet->data;
    const size_t len = event.packet->dataLength;

    if (data[0] == Cmd_WMCapability)
    {
        u64 session;
        if (len != 1+kFastInfoLength || !ReadFastInfo(&data[1], session) || session != WMSession)
        {
            ForgetWMConnection(id);
            enet_peer_disconnect(event.peer, 0);
            return;
        }
        WMCapable |= (1 << id);
        return;
    }

    // Cmd_WMData: version, sender, 0, length, 0, 0, then the packet
    if (!(WMCapable & (1 << id))) return;
    if (len < 8 || data[1] != WMServiceVersion || data[2] != id || data[3] || data[6] || data[7]) return;
    WMServicePacket packet;
    packet.SenderID = (u8)id;
    packet.Connection = WMConnection[id];
    packet.Length = data[4] | (data[5] << 8);
    if (packet.Length != len - 8 || packet.Length > packet.Data.size()) return;
    memcpy(packet.Data.data(), &data[8], packet.Length);
    Platform::Mutex_Lock(NetLock);
    const bool full = !WMReceiveFailed && WMQueue.size() >= 256;
    if (full)
        WMReceiveFailed = true;
    else if (!WMReceiveFailed)
        WMQueue.push_back(packet);
    Platform::Mutex_Unlock(NetLock);
    if (full)
        Platform::Log(Platform::LogLevel::Error, "LAN: too many WMService packets waiting\n");
}

u16 LAN::WMPeers() const
{
    u16 ret = 0;
    for (int i = 0; i < 16; i++)
    {
        if (i == MyPlayer.ID || !(WMCapable & (1 << i))) continue;
        if (!RemotePeers[i] || RemotePeers[i]->state != ENET_PEER_STATE_CONNECTED) continue;
        if (Players[i].Status != Player_Client && Players[i].Status != Player_Host) continue;
        ret |= (1 << i);
    }
    return ret;
}

WMServiceInfo LAN::GetWMServiceInfo() const
{
    if (!Host || !Active || !Fast) return {};
    WMServiceInfo ret;
    ret.Session = WMSession;
    ret.LocalID = MyPlayer.ID;
    ret.Peers = WMPeersNow;
    return ret;
}

// Returns whom it goes to.
u16 LAN::SendWMService(u16 peers, const u8* data, u16 length)
{
    if (!NetThread || length > 2048) return 0;

    peers &= WMPeersNow;
    if (!peers) return 0;

    Platform::Mutex_Lock(NetLock);
    const bool failed = WMReceiveFailed;
    Platform::Mutex_Unlock(NetLock);
    if (failed) return 0;

    std::vector<u8> cmd(8+length);
    const u8 header[8] = {Cmd_WMData, WMServiceVersion, (u8)MyPlayer.ID, 0,
                          (u8)length, (u8)(length >> 8), 0, 0};
    memcpy(cmd.data(), header, sizeof(header));
    if (length) memcpy(cmd.data() + sizeof(header), data, length);
    QueueNetSend(peers, std::move(cmd));
    return peers;
}

int LAN::ReceiveWMService(WMServicePacket& packet)
{
    if (!NetThread) return 0;

    Platform::Mutex_Lock(NetLock);
    const int ret = WMReceiveFailed ? -1 : !WMQueue.empty();
    if (ret > 0)
    {
        packet = WMQueue.front();
        WMQueue.pop_front();
    }
    Platform::Mutex_Unlock(NetLock);

    if (!ret) AskNet(); // for the next call
    return ret;
}

void LAN::ResetWMService()
{
    Platform::Mutex_Lock(NetLock);
    WMQueue.clear();
    WMReceiveFailed = false;
    Platform::Mutex_Unlock(NetLock);
}


void LAN::Begin(int inst)
{
    if (!Host) return;
    if (NetThread) return QueueNetSend(0, {Cmd_PlayerConnect});

    ConnectedBitmask |= (1 << MyPlayer.ID);
    LastHostID = -1;
    LastHostPeer = nullptr;

    u8 cmd = Cmd_PlayerConnect;
    ENetPacket* pkt = enet_packet_create(&cmd, 1, ENET_PACKET_FLAG_RELIABLE);
    enet_host_broadcast(Host, Chan_Cmd, pkt);
}

void LAN::End(int inst)
{
    if (!Host) return;
    if (NetThread) return QueueNetSend(0, {Cmd_PlayerDisconnect});

    ConnectedBitmask &= ~(1 << MyPlayer.ID);

    u8 cmd = Cmd_PlayerDisconnect;
    ENetPacket* pkt = enet_packet_create(&cmd, 1, ENET_PACKET_FLAG_RELIABLE);
    enet_host_broadcast(Host, Chan_Cmd, pkt);
}


int LAN::SendPacketGeneric(u32 type, u8* packet, int len, u64 timestamp)
{
    if (!Host) return 0;
    if (Fast)
    {
        // The game runs on the DS's wireless hardware: WMService did not take
        // it (its library is unknown, or DSi mode). Nobody here would answer,
        // and to WatermelonDS it would end everybody's wireless.
        return 0;
    }

    // TODO make the reliable part optional?
    //u32 flags = ENET_PACKET_FLAG_RELIABLE;
    u32 flags = ENET_PACKET_FLAG_UNSEQUENCED;

    ENetPacket* enetpacket = enet_packet_create(nullptr, sizeof(MPPacketHeader)+len, flags);

    MPPacketHeader pktheader;
    pktheader.Magic = 0x4946494E;
    pktheader.SenderID = MyPlayer.ID;
    pktheader.Type = type;
    pktheader.Length = len;
    pktheader.Timestamp = timestamp;
    memcpy(&enetpacket->data[0], &pktheader, sizeof(MPPacketHeader));
    if (len)
        memcpy(&enetpacket->data[sizeof(MPPacketHeader)], packet, len);

    if (((type & 0xFFFF) == 2) && LastHostPeer)
        enet_peer_send(LastHostPeer, Chan_MP, enetpacket);
    else
        enet_host_broadcast(Host, Chan_MP, enetpacket);
    enet_host_flush(Host);

    return len;
}

int LAN::RecvPacketGeneric(u8* packet, bool block, u64* timestamp)
{
    if (!Host) return 0;
    if (Fast) return 0; // see NetLoop

    ProcessLAN(block ? 2 : 1);
    if (RXQueue.empty()) return 0;

    ENetPacket* enetpacket = RXQueue.front();
    RXQueue.pop();
    MPPacketHeader* header = (MPPacketHeader*)&enetpacket->data[0];

    u32 len = header->Length;
    if (len)
    {
        if (len > 2048) len = 2048;

        memcpy(packet, &enetpacket->data[sizeof(MPPacketHeader)], len);

        if (header->Type == 1)
        {
            LastHostID = header->SenderID;
            LastHostPeer = (ENetPeer*)enetpacket->userData;
        }
    }

    if (timestamp) *timestamp = header->Timestamp;
    enet_packet_destroy(enetpacket);
    return len;
}


int LAN::SendPacket(int inst, u8* packet, int len, u64 timestamp)
{
    return SendPacketGeneric(0, packet, len, timestamp);
}

int LAN::RecvPacket(int inst, u8* packet, u64* timestamp)
{
    return RecvPacketGeneric(packet, false, timestamp);
}


int LAN::SendCmd(int inst, u8* packet, int len, u64 timestamp)
{
    return SendPacketGeneric(1, packet, len, timestamp);
}

int LAN::SendReply(int inst, u8* packet, int len, u64 timestamp, u16 aid)
{
    return SendPacketGeneric(2 | (aid<<16), packet, len, timestamp);
}

int LAN::SendAck(int inst, u8* packet, int len, u64 timestamp)
{
    return SendPacketGeneric(3, packet, len, timestamp);
}

int LAN::RecvHostPacket(int inst, u8* packet, u64* timestamp)
{
    if (LastHostID != -1)
    {
        // check if the host is still connected

        if (!(ConnectedBitmask & (1<<LastHostID)))
            return -1;
    }

    return RecvPacketGeneric(packet, true, timestamp);
}

u16 LAN::RecvReplies(int inst, u8* packets, u64 timestamp, u16 aidmask)
{
    if (!Host) return 0;
    if (Fast) return 0; // nothing was sent, see SendPacketGeneric

    u16 ret = 0;
    u16 myinstmask = 1 << MyPlayer.ID;

    if ((myinstmask & ConnectedBitmask) == ConnectedBitmask)
        return 0;

    for (;;)
    {
        ProcessLAN(2);
        if (RXQueue.empty())
        {
            // no more replies available
            return ret;
        }

        ENetPacket* enetpacket = RXQueue.front();
        RXQueue.pop();
        MPPacketHeader* header = (MPPacketHeader*)&enetpacket->data[0];
        bool good = true;
        if ((header->Type & 0xFFFF) != 2)
            good = false;
        else if (header->Timestamp < (timestamp - 32))
            good = false;

        if (good)
        {
            u32 len = header->Length;
            if (len)
            {
                if (len > 1024) len = 1024;

                u32 aid = header->Type >> 16;
                memcpy(&packets[(aid-1)*1024], &enetpacket->data[sizeof(MPPacketHeader)], len);

                ret |= (1<<aid);
            }

            myinstmask |= (1<<header->SenderID);
            if (((myinstmask & ConnectedBitmask) == ConnectedBitmask) ||
                ((ret & aidmask) == aidmask))
            {
                // all the clients have sent their reply
                enet_packet_destroy(enetpacket);
                return ret;
            }
        }

        enet_packet_destroy(enetpacket);
    }
}

}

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

#ifndef LAN_H
#define LAN_H

#include <atomic>
#include <deque>
#include <string>
#include <vector>
#include <map>
#include <queue>

#include <enet/enet.h>

#ifndef socket_t
    #ifdef __WIN32__
        #include <winsock2.h>
        #define socket_t    SOCKET
    #else
        #define socket_t    int
    #endif
#endif

#include "types.h"
#include "Platform.h"
#include "MPInterface.h"

namespace melonDS
{

class LAN : public MPInterface
{
public:
    LAN() noexcept;
    LAN(const LAN&) = delete;
    LAN& operator=(const LAN&) = delete;
    LAN(LAN&& other) = delete;
    LAN& operator=(LAN&& other) = delete;
    ~LAN() noexcept;

    enum PlayerStatus
    {
        Player_None = 0,        // no player in this entry
        Player_Client,          // game client
        Player_Host,            // game host
        Player_Connecting,      // player still connecting
        Player_Disconnected,    // player disconnected
    };

    struct Player
    {
        int ID;
        char Name[32];
        PlayerStatus Status;
        u32 Address;

        bool IsLocalPlayer;
        u16 Port;   // [NX2] fast rooms only; where the padding was
        u32 Ping;
    };

    struct DiscoveryData
    {
        u32 Magic;
        u32 Version;
        u32 Tick;
        char SessionName[64];
        u8 NumPlayers;
        u8 MaxPlayers;
        u8 Status; // 0=idle 1=playing

        // [NX2] A fast room (see StartHost).
        bool Fast() const;
    };

    bool StartDiscovery();
    void EndDiscovery();

    // [NX2] fast: a room for WMService in place of the DS's wireless frames,
    // with WatermelonDS's protocol, which its rooms understand. The other
    // kind is upstream's, unchanged. Neither lets the other's players in.
    bool StartHost(const char* player, int numplayers, bool fast = false);
    bool StartClient(const char* player, const char* host, bool fast = false);
    bool IsFast() const { return Fast; }
    // After StartClient failed: that room is of the other kind.
    bool IsOtherKind() const { return OtherKind; }
    void EndSession();

    // Where host beacons also go besides 255.255.255.255 (network order, 0:
    // nowhere else). The Switch frontend sets its subnet's broadcast
    // address: what the Switch sends to 255.255.255.255 never arrives.
    void SetExtraBroadcast(u32 address) { ExtraBroadcast = address; }

    std::map<u32, DiscoveryData> GetDiscoveryList();
    std::vector<Player> GetPlayerList();
    int GetNumPlayers() { return NumPlayers; }

    // Of a fast room's network thread since the last call, in µs: the longest
    // time in the network's calls, and the longest from one round to the next.
    void TakeNetTimes(u32& longestcall, u32& longestgap);
    int GetMaxPlayers() { return MaxPlayers; }

    void Process() override;

    void Begin(int inst) override;
    void End(int inst) override;

    int SendPacket(int inst, u8* data, int len, u64 timestamp) override;
    int RecvPacket(int inst, u8* data, u64* timestamp) override;
    int SendCmd(int inst, u8* data, int len, u64 timestamp) override;
    int SendReply(int inst, u8* data, int len, u64 timestamp, u16 aid) override;
    int SendAck(int inst, u8* data, int len, u64 timestamp) override;
    int RecvHostPacket(int inst, u8* data, u64* timestamp) override;
    u16 RecvReplies(int inst, u8* data, u64 timestamp, u16 aidmask) override;

    WMServiceInfo GetWMServiceInfo() const override;
    u16 SendWMService(u16 peers, const u8* data, u16 length) override;
    int ReceiveWMService(WMServicePacket& packet) override;
    void ResetWMService() override;

private:
    bool Inited;
    bool Active;
    bool IsHost;

    ENetHost* Host;
    ENetPeer* RemotePeers[16];

    socket_t DiscoverySocket;
    u32 DiscoveryLastTick;
    u32 ExtraBroadcast = 0;
    std::map<u32, DiscoveryData> DiscoveryList;
    Platform::Mutex* DiscoveryMutex;

    Player Players[16];
    std::atomic<int> NumPlayers;
    int MaxPlayers;
    Platform::Mutex* PlayersMutex;

    Player MyPlayer;
    u32 HostAddress;

    u16 ConnectedBitmask;

    int MPRecvTimeout;
    int LastHostID;
    ENetPeer* LastHostPeer;
    std::queue<ENetPacket*> RXQueue;

    u32 FrameCount;

    // Fast rooms.
    bool Fast = false;
    bool OtherKind = false;
    u64 WMSession = 0;          // made by the host, the same for all
    u16 WMCapable = 0;          // who has said that they have WMService
    u64 WMConnection[16] {};    // told apart from earlier players of the same number
    u64 WMConnectionCount = 0;
    std::atomic<u16> WMPeersNow {0}; // WMPeers(), for the emulator's thread

    // From its start to its end a fast room's network is a thread's (NetLoop):
    // ENet, the sockets and everything about the room above. A call into the
    // network can take long (now and then 60 ms on a Switch 1), and somebody
    // who loads a game for seconds has to go on answering, or is dropped.
    // The emulator's thread only uses what is under NetLock, which is never
    // held during a call into the network.
    struct NetSend
    {
        u16 Peers; // 0: for all, a command that says whether our wifi is on
        std::vector<u8> Data;
    };
    Platform::Thread* NetThread = nullptr;
    Platform::Semaphore* NetWake;
    std::atomic<bool> NetStop {false};
    std::atomic<bool> NetAsked {false}; // NetWake was posted, and not seen yet
    Platform::Mutex* NetLock;
    std::vector<NetSend> NetSends;
    std::deque<WMServicePacket> WMQueue;
    bool WMReceiveFailed = false;
    std::atomic<u32> NetLongestCall {0}; // µs, since TakeNetTimes()
    std::atomic<u32> NetLongestGap {0};

    void ProcessDiscovery();

    void HostUpdatePlayerList();
    void ClientUpdatePlayerList();

    // Tells a player who has just come in that this one's wifi is on already:
    // Begin() told only those who were there.
    void TellConnected(ENetPeer* peer);

    u32 Protocol() const;
    void SetTrafficPriority();
    void NewWMConnection(int id);
    void ForgetWMConnection(int id);
    void SendWMCapability(ENetPeer* peer);
    void ProcessWMEvent(const ENetEvent& event);
    bool CheckFastPlayerList(const ENetPeer* from, Player* list) const;
    void DropReplacedPeers();
    int FindPeerID(const ENetPeer* peer) const;
    u16 WMPeers() const;

    bool StartNetThread();
    void StopNetThread();
    void NetLoop();
    void LetPeerBeSilent(ENetPeer* peer);
    void AskNet();
    void QueueNetSend(u16 peers, std::vector<u8>&& data);
    void SendQueued();
    void UpdatePings();

    void ProcessHostEvent(ENetEvent& event);
    void ProcessClientEvent(ENetEvent& event);
    void ProcessEvent(ENetEvent& event);
    void ProcessLAN(int type);

    int SendPacketGeneric(u32 type, u8* packet, int len, u64 timestamp);
    int RecvPacketGeneric(u8* packet, bool block, u64* timestamp);
};

}

#endif // LAN_H

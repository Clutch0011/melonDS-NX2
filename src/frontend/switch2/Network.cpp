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

#include "Lang.h"
#include "Log.h"

#include "LAN.h"
#include "MPInterface.h"
#include "Net.h"
#include "Net_Slirp.h"
#include "WMService.h"

#include <algorithm>
#include <arpa/inet.h>
#include <memory>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace Switch2
{
namespace Network
{

namespace
{

Mutex SocketLock;    // guards SocketUsers
int SocketUsers = 0;

bool Internet = false;
bool InternetFailed = false; // a start failed: not again before StopInternet
InternetNotice Notice = InternetNotice::None;
bool Lan = false;

// The session (main thread).
bool Looking = false;
bool InLanSession = false;
bool Hosting = false;
u32 Broadcast = 0; // the subnet's, for host beacons (LAN::SetExtraBroadcast)

// For the notes: who was there at the last Tick, by player ID.
struct Seen
{
    std::string Name;
    int Status = 0;
    bool Local = false;
};
Seen Last[16];
// The host sends the player list a moment after a join: who shows up in the
// first seconds was there already (no notes).
u64 QuietUntilUS = 0;
std::vector<std::string> LanNotices;

// Platform's MP_* calls since the last log line.
struct CallStats
{
    u32 Count = 0;
    u64 US = 0, MaxUS = 0;
    u32 Incomplete = 0;
};
CallStats Calls[4];
u64 LastLogUS = 0;

melonDS::LAN* TheLan()
{
    return Lan ? static_cast<melonDS::LAN*>(&melonDS::MPInterface::Get()) : nullptr;
}

const char* StatusName(int status)
{
    switch (status)
    {
    case melonDS::LAN::Player_Client: return "client";
    case melonDS::LAN::Player_Host: return "host";
    case melonDS::LAN::Player_Connecting: return "connecting";
    case melonDS::LAN::Player_Disconnected: return "disconnected";
    default: return "none";
    }
}

u64 NowUS()
{
    return armTicksToNs(armGetSystemTick()) / 1000;
}

// ---------------------------------------------------------------------------
// The internet's traffic (main thread only: the core's Net_* calls, Tick).

// What happened since the last log line, and since the internet came on.
struct Traffic
{
    u32 Checks = 0; // receive calls, those that found a frame too
    u64 CheckUS = 0;
    u32 CheckMaxUS = 0;
    u32 InFrames = 0, OutFrames = 0;
    u64 InBytes = 0, OutBytes = 0;
    u64 SendUS = 0;
    u32 SendMaxUS = 0;

    bool Empty() const { return !Checks && !OutFrames; }
    void Add(const Traffic& t)
    {
        Checks += t.Checks;
        CheckUS += t.CheckUS;
        CheckMaxUS = std::max(CheckMaxUS, t.CheckMaxUS);
        InFrames += t.InFrames;
        OutFrames += t.OutFrames;
        InBytes += t.InBytes;
        OutBytes += t.OutBytes;
        SendUS += t.SendUS;
        SendMaxUS = std::max(SendMaxUS, t.SendMaxUS);
    }
};
Traffic Second, Session;
u64 SecondStartUS = 0, SessionStartUS = 0;

// The frames described in the log since the internet came on, at most
// kMaxNotes so that a long online game does not fill it.
constexpr int kMaxNotes = 200;
int Notes = 0;
// A send slower than this is logged on its own line: upstream's Net_Slirp
// looks up the DS's DNS queries to melonAP with getaddrinfo, on this thread.
constexpr u32 kSlowSendUS = 2000;

// melonAP's DNS server in upstream's Net_Slirp (kDNSIP): queries to it are
// answered with the Switch's own resolver.
constexpr u8 kMelonDNS[4] = {10, 64, 0, 2};

// GameSpy's ports: the game servers' UDP (QR2), the login server (GPCM) and
// the server browser.
constexpr u16 kServersPort = 27900;
constexpr u16 kLoginPort = 29900;
constexpr u16 kBrowserPort = 28910;

u16 Be16(const u8* p)
{
    return (u16)((p[0] << 8) | p[1]);
}

std::string Ip4(const u8* p)
{
    char s[16];
    snprintf(s, sizeof(s), "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
    return s;
}

bool Note()
{
    if (Notes > kMaxNotes)
        return false;
    if (++Notes > kMaxNotes)
    {
        LogPrint("net: (%d frames described: no more until the internet starts again)\n", kMaxNotes);
        return false;
    }
    return true;
}

// The other ends of the DS's UDP traffic since the internet came on: the
// game servers and the other players. Each is logged when it appears, when
// it first answers, and with its totals when the internet stops.
struct Peer
{
    u8 Ip[4];
    u16 Port, DSPort;
    u32 In = 0, Out = 0;
    u64 FirstUS = 0, LastInUS = 0, LastOutUS = 0;
};
constexpr size_t kMaxPeers = 96;
std::vector<Peer> Peers;
bool PeersFull = false;

// The match commands described since the internet came on (DescribeMatch).
constexpr int kMaxMatchNotes = 300;
int MatchNotes = 0;

// The address the DS last told the game servers.
std::string Announced;

bool PrivateIp(const u8* p)
{
    return p[0] == 10 || p[0] == 127 || p[0] == 255 || (p[0] == 172 && (p[1] & 0xF0) == 16) ||
           (p[0] == 192 && p[1] == 168) || (p[0] == 169 && p[1] == 254);
}

// An address for the log: people share their logs, and a player's public
// address is not theirs to share.
std::string PeerIp(const u8* p)
{
    if (PrivateIp(p))
        return Ip4(p);
    char s[16];
    snprintf(s, sizeof(s), "%u.%u.x.x", p[0], p[1]);
    return s;
}

double SessionSeconds(u64 us)
{
    return us > SessionStartUS ? (us - SessionStartUS) / 1e6 : 0.0;
}

void NotePeer(bool out, const u8* ip, u16 port, u16 dsPort)
{
    const u64 now = NowUS();
    for (Peer& p : Peers)
    {
        if (p.DSPort != dsPort || p.Port != port || memcmp(p.Ip, ip, 4))
            continue;
        if (!out && !p.In)
            LogPrint("net: UDP %s:%u answers the DS's port %u after %.1f ms\n", PeerIp(ip).c_str(), port, dsPort,
                     (now - p.FirstUS) / 1000.0);
        else if (out && !p.Out)
            LogPrint("net: UDP the DS's port %u answers %s:%u after %.1f ms\n", dsPort, PeerIp(ip).c_str(), port,
                     (now - p.FirstUS) / 1000.0);
        (out ? p.Out : p.In)++;
        (out ? p.LastOutUS : p.LastInUS) = now;
        return;
    }
    if (Peers.size() >= kMaxPeers)
    {
        if (!PeersFull)
            LogPrint("net: (%d UDP peers: no more are noted until the internet starts again)\n", (int)kMaxPeers);
        PeersFull = true;
        return;
    }
    Peer p;
    memcpy(p.Ip, ip, 4);
    p.Port = port;
    p.DSPort = dsPort;
    p.FirstUS = now;
    (out ? p.Out : p.In) = 1;
    (out ? p.LastOutUS : p.LastInUS) = now;
    Peers.push_back(p);
    LogPrint(out ? "net: UDP the DS's port %u sends to %s:%u\n" : "net: UDP the DS's port %u gets a frame from %s:%u\n",
             dsPort, PeerIp(ip).c_str(), port);
}

void LogPeers()
{
    for (const Peer& p : Peers)
        LogPrint("net: UDP port %u with %s:%u: in %u (last at %.1f s), out %u (last at %.1f s), from %.1f s\n", p.DSPort,
                 PeerIp(p.Ip).c_str(), p.Port, p.In, SessionSeconds(p.LastInUS), p.Out, SessionSeconds(p.LastOutUS),
                 SessionSeconds(p.FirstUS));
}

// The value of a key in the heartbeat to the game servers (GameSpy's QR2):
// keys and values, each ended by a 0.
std::string HeartbeatValue(const u8* data, int len, const char* key)
{
    const size_t keyLen = strlen(key) + 1;
    const u8* at = (const u8*)memmem(data, len, key, keyLen);
    if (!at)
        return "";
    const char* value = (const char*)at + keyLen;
    const int left = len - (int)(at - data) - (int)keyLen;
    return std::string(value, strnlen(value, left));
}

void DescribeHeartbeat(const u8* data, int len)
{
    if (len < 6 || data[0] != 3)
        return;
    const std::string ip = HeartbeatValue(data, len, "localip0");
    if (ip.empty())
        return;
    const std::string address = ip + ":" + HeartbeatValue(data, len, "localport");
    if (address == Announced)
        return;
    Announced = address;
    LogPrint("net: the DS tells the game servers its address: %s\n", address.c_str());
}

// The commands with which two games arrange a match (Nintendo's DWC): as
// text in the login server's messages between friends ("GPCM3vMAT", the
// command's byte, decimal numbers), in binary otherwise ("SBCM" or its
// magic, the version, the command). TELL_ADDR carries the sender's private
// address, for a player with the same public one.
void DescribeMatch(bool out, const u8* data, int len)
{
    static const char* const kNames[] = {"?", "RESERVATION", "RESV_OK", "RESV_DENY", "RESV_WAIT", "RESV_CANCEL",
                                         "TELL_ADDR", "NEW_PID_AID", "LINK_CLS_REQ", "LINK_CLS_SUC", "CLOSE_LINK",
                                         "RESV_PRIOR", "CANCEL", "CANCEL_SYN", "CANCEL_SYN_ACK", "CANCEL_ACK"};
    static const u8 kMagic[4] = {0xBB, 0x49, 0xCC, 0x4D};
    constexpr u8 kTellAddr = 6;

    const u8* const end = data + len;
    for (const u8* p = data; end - p >= 9;)
    {
        u8 command = 0;
        std::string address;
        const u8* text = (const u8*)memmem(p, end - p, "vMAT", 4);
        const u8* binary = (const u8*)memmem(p, end - p, kMagic, 4);
        if (!binary)
            binary = (const u8*)memmem(p, end - p, "SBCM", 4);
        if (text && end - text > 4)
        {
            command = text[4];
            p = text + 5;
            unsigned ip = 0, port = 0;
            const std::string numbers((const char*)p, std::min<size_t>(end - p, 24));
            if (command == kTellAddr && sscanf(numbers.c_str(), "%u/%u", &ip, &port) == 2)
                address = PeerIp((const u8*)&ip) + ":" + std::to_string(port);
        }
        else if (binary && end - binary >= 0x14)
        {
            command = binary[8];
            p = binary + 0x14;
            if (command == kTellAddr && end - p >= 8)
                address = PeerIp(p) + ":" + std::to_string(p[4] | (p[5] << 8));
        }
        else
            return;
        if (MatchNotes >= kMaxMatchNotes)
            return;
        if (++MatchNotes == kMaxMatchNotes)
            LogPrint("net: (%d match commands described: no more until the internet starts again)\n", kMaxMatchNotes);
        LogPrint("net: match command %s %u %s%s%s\n", out ? "sent:" : "received:", command,
                 command < std::size(kNames) ? kNames[command] : "", address.empty() ? "" : " ", address.c_str());
    }
}

// A DNS name at off in the message, following compression pointers; off
// moves past it. False when it is malformed.
bool DnsName(const u8* msg, int len, int& off, std::string& out)
{
    out.clear();
    int pos = off, hops = 0;
    bool jumped = false;
    for (;;)
    {
        if (pos >= len)
            return false;
        const u8 l = msg[pos];
        if (l == 0)
        {
            pos++;
            break;
        }
        if ((l & 0xC0) == 0xC0)
        {
            if (pos + 1 >= len || ++hops > 16)
                return false;
            if (!jumped)
                off = pos + 2;
            jumped = true;
            pos = ((l & 0x3F) << 8) | msg[pos + 1];
            continue;
        }
        if ((l & 0xC0) || pos + 1 + l > len || out.size() + l > 255)
            return false;
        if (!out.empty())
            out += '.';
        for (int i = 0; i < l; i++)
        {
            const char c = (char)msg[pos + 1 + i];
            out += (c > 32 && c < 127) ? c : '?';
        }
        pos += 1 + l;
    }
    if (!jumped)
        off = pos;
    if (out.empty())
        out = ".";
    return true;
}

void DescribeDns(bool out, const u8* src, const u8* dst, const u8* msg, int len)
{
    if (len < 12)
        return;
    const u16 id = Be16(msg), flags = Be16(msg + 2), questions = Be16(msg + 4), answers = Be16(msg + 6);
    int off = 12;
    std::string name;
    if (questions < 1 || !DnsName(msg, len, off, name) || off + 4 > len)
        return;
    const u16 qtype = Be16(msg + off);
    off += 4;
    for (int q = 1; q < questions; q++) // only the first is shown
    {
        std::string skip;
        if (!DnsName(msg, len, off, skip) || off + 4 > len)
            return;
        off += 4;
    }
    if (out)
    {
        if (!Note())
            return;
        const bool melon = !memcmp(dst, kMelonDNS, 4);
        LogPrint("net: DNS query #%04X %s (type %u) to %s%s\n", id, name.c_str(), qtype, Ip4(dst).c_str(),
                 melon ? " (melonAP: the Switch's resolver answers)" : "");
        return;
    }
    std::string addresses;
    for (int a = 0; a < answers && a < 16; a++)
    {
        std::string owner;
        if (!DnsName(msg, len, off, owner) || off + 10 > len)
            break;
        const u16 type = Be16(msg + off), rdlen = Be16(msg + off + 8);
        off += 10;
        if (off + rdlen > len)
            break;
        if (type == 1 && rdlen == 4)
            addresses += (addresses.empty() ? "" : ", ") + Ip4(msg + off);
        off += rdlen;
    }
    if (!Note())
        return;
    if (addresses.empty())
        LogPrint("net: DNS answer #%04X %s: no address (rcode %u) from %s\n", id, name.c_str(), flags & 0xF,
                 Ip4(src).c_str());
    else
        LogPrint("net: DNS answer #%04X %s -> %s from %s\n", id, name.c_str(), addresses.c_str(), Ip4(src).c_str());
}

void DescribeDhcp(bool out, const u8* msg, int len)
{
    // The fixed part, then the magic cookie 63 82 53 63 and the options.
    if (len < 240 || Be16(msg + 236) != 0x6382 || Be16(msg + 238) != 0x5363)
        return;
    int type = 0;
    std::string router, dns;
    for (int off = 240; off < len;)
    {
        const u8 code = msg[off];
        if (code == 0)
        {
            off++;
            continue;
        }
        if (code == 255 || off + 1 >= len)
            break;
        const int l = msg[off + 1];
        const u8* v = msg + off + 2;
        if (off + 2 + l > len)
            break;
        if (code == 53 && l >= 1)
            type = v[0];
        else if (code == 3 && l >= 4)
            router = Ip4(v);
        else if (code == 6 && l >= 4)
            dns = Ip4(v);
        off += 2 + l;
    }
    static const char* const kTypes[] = {"?", "discover", "offer", "request", "decline", "ack", "nak", "release", "inform"};
    const char* what = type >= 1 && type <= 8 ? kTypes[type] : kTypes[0];
    if (!Note())
        return;
    if (out)
        LogPrint("net: DHCP %s from the DS\n", what);
    else
        LogPrint("net: DHCP %s: address %s, router %s, DNS %s\n", what, Ip4(msg + 16).c_str(),
                 router.empty() ? "-" : router.c_str(), dns.empty() ? "-" : dns.c_str());
}

// An Ethernet frame (what melonAP passes on): IPv4 over UDP or TCP only.
void Describe(bool out, const u8* f, int len)
{
    if (len < 14 + 20 || Be16(f + 12) != 0x0800)
        return;
    const u8* ip = f + 14;
    const int ihl = (ip[0] & 0x0F) * 4;
    if ((ip[0] >> 4) != 4 || ihl < 20 || 14 + ihl > len)
        return;
    const int end = std::min(len, 14 + (int)Be16(ip + 2)); // without the Ethernet padding
    const u8 protocol = ip[9];
    const u8* src = ip + 12;
    const u8* dst = ip + 16;
    const u8* l4 = ip + ihl;
    const int l4len = end - (14 + ihl);
    if (protocol == 17 && l4len >= 8)
    {
        const u16 sport = Be16(l4), dport = Be16(l4 + 2);
        if ((out && dport == 53) || (!out && sport == 53))
            DescribeDns(out, src, dst, l4 + 8, l4len - 8);
        else if ((out && dport == 67) || (!out && sport == 67))
            DescribeDhcp(out, l4 + 8, l4len - 8);
        else if (sport != 67 && dport != 67)
        {
            NotePeer(out, out ? dst : src, out ? dport : sport, out ? sport : dport);
            if (out && dport == kServersPort)
                DescribeHeartbeat(l4 + 8, l4len - 8);
            DescribeMatch(out, l4 + 8, l4len - 8);
        }
    }
    else if (protocol == 6 && l4len >= 20)
    {
        const u8 flags = l4[13];
        if (out && (flags & 0x12) == 0x02 && Note()) // SYN without ACK
            LogPrint("net: TCP connect to %s:%u\n", Ip4(dst).c_str(), Be16(l4 + 2));
        else if (!out && (flags & 0x04) && Note()) // RST
            LogPrint("net: TCP reset from %s:%u\n", Ip4(src).c_str(), Be16(l4));
        const u16 server = out ? Be16(l4 + 2) : Be16(l4);
        const int header = (l4[12] >> 4) * 4;
        if ((server == kLoginPort || server == kBrowserPort) && header >= 20 && l4len > header)
            DescribeMatch(out, l4 + header, l4len - header);
    }
}

void LogTraffic(const char* what, const Traffic& t, u64 us)
{
    const double seconds = us / 1e6;
    LogPrint("net: internet %s %.2f s: checks %u (avg %.1f us, max %u us, %.2f%% of the time), in %u frames %.1f KB, "
             "out %u frames %.1f KB, sends %.2f ms (max %.2f ms)\n",
             what, seconds, t.Checks, t.Checks ? (double)t.CheckUS / t.Checks : 0.0, t.CheckMaxUS,
             us ? t.CheckUS * 100.0 / us : 0.0, t.InFrames, t.InBytes / 1024.0, t.OutFrames, t.OutBytes / 1024.0,
             t.SendUS / 1000.0, t.SendMaxUS / 1000.0);
}

// The Switch's connection, in the log too. host is the Switch's address on
// its network (left as it is when there is none).
void LogConnection(bool* connected, melonDS::Net_Slirp::HostNetwork* host)
{
    const Result rcInit = nifmInitialize(NifmServiceType_User);
    NifmInternetConnectionType type = (NifmInternetConnectionType)0;
    NifmInternetConnectionStatus status = (NifmInternetConnectionStatus)0;
    u32 strength = 0;
    u32 ip = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
    Result rcStatus = rcInit, rcIp = rcInit;
    if (R_SUCCEEDED(rcInit))
    {
        rcStatus = nifmGetInternetConnectionStatus(&type, &strength, &status);
        rcIp = nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns1, &dns2);
        nifmExit();
    }
    const bool up = R_SUCCEEDED(rcStatus) && status == NifmInternetConnectionStatus_Connected;
    LogPrint("net: the Switch's connection: %s (status rc 0x%x, type %d: 1 Wi-Fi 2 ethernet, strength %u, status %d); "
             "ip rc 0x%x %s mask %s gateway %s dns %s %s\n",
             up ? "connected" : "NOT connected", rcStatus, (int)type, strength, (int)status, rcIp,
             Ip4((const u8*)&ip).c_str(), Ip4((const u8*)&mask).c_str(), Ip4((const u8*)&gateway).c_str(),
             Ip4((const u8*)&dns1).c_str(), Ip4((const u8*)&dns2).c_str());
    if (connected)
        *connected = up;
    if (host && up && R_SUCCEEDED(rcIp))
    {
        // nifm's are in network byte order.
        host->IP = __builtin_bswap32(ip);
        host->Mask = __builtin_bswap32(mask);
        host->Gateway = __builtin_bswap32(gateway);
    }
}

}

bool MayBeOnline()
{
    if (R_FAILED(nifmInitialize(NifmServiceType_User)))
        return true; // then the request tells
    NifmInternetConnectionType type;
    NifmInternetConnectionStatus status;
    u32 strength = 0, ip = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
    const bool connected = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status)) &&
                           status == NifmInternetConnectionStatus_Connected;
    const bool address = R_SUCCEEDED(nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns1, &dns2)) && ip != 0;
    nifmExit();
    return connected || address;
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

static bool InternetBlocked = false;

void BlockInternet()
{
    InternetBlocked = true;
    LogPrint("net: the internet stays off until the app starts again (USB test link)\n");
}

bool EnsureInternet()
{
    if (InternetBlocked)
        return false;
    if (Internet)
        return true;
    if (InternetFailed)
        return false;
    if (R_FAILED(AcquireSockets("the internet")))
    {
        InternetFailed = true;
        Notice = InternetNotice::StartFailed;
        LogPrint("net: the internet did not start (no sockets)\n");
        return false;
    }
    bool connected = true;
    melonDS::Net_Slirp::HostNetwork host;
    LogConnection(&connected, &host);
    if (!connected)
        Notice = InternetNotice::NotConnected;
    const u64 start = NowUS();
    DSNet().SetDriver(std::make_unique<melonDS::Net_Slirp>(
        [](const u8* data, int len) { DSNet().RXEnqueue(data, len); }, host));
    Internet = true;
    Second = Session = Traffic();
    SecondStartUS = SessionStartUS = NowUS();
    Notes = MatchNotes = 0;
    Peers.clear();
    PeersFull = false;
    Announced.clear();
    LogPrint("net: internet on (slirp, made in %.1f ms)\n", (NowUS() - start) / 1000.0);
    return true;
}

void StopInternet()
{
    InternetFailed = false;
    Notice = InternetNotice::None;
    if (!Internet)
        return;
    // Frames still queued for the DS would reach it from the next start.
    u8 frame[2048];
    int dropped = 0;
    while (dropped < 1000 && DSNet().RecvPacket(frame, 0) > 0)
        dropped++;
    DSNet().SetDriver(nullptr);
    Internet = false;
    ReleaseSockets("the internet");
    Session.Add(Second);
    LogPeers();
    LogTraffic("off after", Session, NowUS() - SessionStartUS);
    if (dropped)
        LogPrint("net: %d frames for the DS dropped\n", dropped);
}

bool InternetOn()
{
    return Internet;
}

InternetNotice TakeInternetNotice()
{
    const InternetNotice n = Notice;
    Notice = InternetNotice::None;
    return n;
}

void NoteInternetSend(const u8* frame, int len, u64 us)
{
    Second.OutFrames++;
    Second.OutBytes += len;
    Second.SendUS += us;
    Second.SendMaxUS = std::max(Second.SendMaxUS, (u32)us);
    Describe(true, frame, len);
    if (us >= kSlowSendUS)
        LogPrint("net: a send of %d bytes took %.1f ms\n", len, us / 1000.0);
}

void NoteInternetRecv(const u8* frame, int len, u64 us)
{
    Second.Checks++;
    Second.CheckUS += us;
    Second.CheckMaxUS = std::max(Second.CheckMaxUS, (u32)us);
    if (len <= 0)
        return;
    Second.InFrames++;
    Second.InBytes += len;
    Describe(false, frame, len);
}

static void TickInternet()
{
    if (!Internet)
        return;
    const u64 now = NowUS();
    if (now - SecondStartUS < 1000000)
        return;
    if (!Second.Empty())
        LogTraffic("last", Second, now - SecondStartUS);
    Session.Add(Second);
    Second = Traffic();
    SecondStartUS = now;
}

bool StartLan()
{
    if (Lan)
        return true;
    if (R_FAILED(AcquireSockets("LAN")))
        return false;
    melonDS::MPInterface::Set(melonDS::MPInterface_LAN);
    Lan = true;
    const u32 ip = QueryLocalIp(&Broadcast);
    TheLan()->SetExtraBroadcast(Broadcast);
    in_addr a = {ip}, b = {Broadcast};
    char ipText[16];
    snprintf(ipText, sizeof(ipText), "%s", inet_ntoa(a));
    LogPrint("net: LAN on; this console %s, host beacons also to %s\n", ipText, inet_ntoa(b));
    return true;
}

void StopLan()
{
    if (!Lan)
        return;
    LeaveSession();
    StopBrowsing();
    melonDS::MPInterface::Set(melonDS::MPInterface_Dummy);
    Lan = false;
    ReleaseSockets("LAN");
    LogPrint("net: LAN off\n");
}

bool LanOn()
{
    return Lan;
}

u32 QueryLocalIp(u32* broadcast)
{
    u32 ip = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
    if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User)))
    {
        if (R_FAILED(nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns1, &dns2)))
            ip = mask = 0;
        nifmExit();
    }
    if (broadcast)
        *broadcast = (ip && mask && mask != 0xFFFFFFFF) ? (ip | ~mask) : 0;
    return ip;
}

bool StartBrowsing()
{
    if (Looking || InLanSession)
        return Looking;
    if (!StartLan())
        return false;
    Looking = TheLan()->StartDiscovery();
    LogPrint("net: looking for games %s\n", Looking ? "(UDP 7063)" : "failed: port 7063 in use?");
    if (!Looking)
        StopLan();
    return Looking;
}

void StopBrowsing()
{
    if (!Looking)
        return;
    TheLan()->EndDiscovery();
    Looking = false;
    if (!InLanSession)
        StopLan();
}

bool Browsing()
{
    return Looking;
}

std::vector<FoundGame> FoundGames()
{
    std::vector<FoundGame> out;
    if (!Looking)
        return out;
    for (const auto& [ip, game] : TheLan()->GetDiscoveryList())
        out.push_back({htonl(ip), game.SessionName, game.NumPlayers, game.MaxPlayers, game.Status == 1,
                       game.Fast() ? RoomKind::Fast : RoomKind::PC});
    std::sort(out.begin(), out.end(), [](const FoundGame& a, const FoundGame& b) { return a.Name < b.Name; });
    return out;
}

// What fits LAN's 31 bytes of a name, cut between UTF-8 characters.
static std::string LanName(const std::string& name)
{
    size_t n = std::min<size_t>(name.size(), 31);
    while (n > 0 && n < name.size() && ((u8)name[n] & 0xC0) == 0x80)
        n--;
    return name.substr(0, n);
}

static const char* KindName()
{
    return TheLan()->IsFast() ? "fast" : "PC";
}

static void StartSession(bool host)
{
    InLanSession = true;
    Hosting = host;
    for (Seen& s : Last)
        s = Seen();
    QuietUntilUS = NowUS() + 2000000;
    for (CallStats& c : Calls)
        c = CallStats();
    LastLogUS = NowUS();
}

bool HostSession(const std::string& player, int maxPlayers, RoomKind kind)
{
    if (InLanSession)
        return false;
    // The host's own discovery socket (beacons) takes port 7063.
    const bool wasLooking = Looking;
    if (Looking)
    {
        TheLan()->EndDiscovery();
        Looking = false;
    }
    if (!StartLan())
        return false;
    const std::string name = LanName(player);
    if (!TheLan()->StartHost(name.c_str(), std::clamp(maxPlayers, 2, 16), kind == RoomKind::Fast))
    {
        LogPrint("net: cannot host a game (UDP 7064 in use?)\n");
        if (wasLooking)
            StartBrowsing();
        else
            StopLan();
        return false;
    }
    StartSession(true);
    LogPrint("net: hosting \"%s\" for %d players, %s room\n", name.c_str(), maxPlayers, KindName());
    return true;
}

bool JoinSession(const std::string& player, const std::string& address, RoomKind kind)
{
    if (InLanSession)
        return false;
    const bool wasLooking = Looking;
    if (Looking)
    {
        TheLan()->EndDiscovery();
        Looking = false;
    }
    if (!StartLan())
        return false;
    const std::string name = LanName(player);
    const u64 start = NowUS();
    bool joined = TheLan()->StartClient(name.c_str(), address.c_str(), kind == RoomKind::Fast);
    if (!joined && TheLan()->IsOtherKind())
        joined = TheLan()->StartClient(name.c_str(), address.c_str(), kind != RoomKind::Fast);
    if (!joined)
    {
        LogPrint("net: cannot join the game at %s (%.1f s)\n", address.c_str(), (NowUS() - start) / 1e6);
        if (wasLooking)
            StartBrowsing();
        else
            StopLan();
        return false;
    }
    StartSession(false);
    LogPrint("net: joined the game at %s as \"%s\" in %.0f ms, %s room\n", address.c_str(), name.c_str(),
             (NowUS() - start) / 1000.0, KindName());
    return true;
}

void LeaveSession()
{
    if (!InLanSession)
        return;
    TheLan()->EndSession();
    InLanSession = Hosting = false;
    LogPrint("net: left the session\n");
    if (!Looking)
        StopLan();
}

bool InSession()
{
    return InLanSession;
}

bool InFastSession()
{
    return InLanSession && TheLan()->IsFast();
}

bool IsHost()
{
    return InLanSession && Hosting;
}

std::vector<SessionPlayer> Players()
{
    std::vector<SessionPlayer> out;
    if (!InLanSession)
        return out;
    for (const melonDS::LAN::Player& p : TheLan()->GetPlayerList())
    {
        const PlayerState state = p.Status == melonDS::LAN::Player_Host         ? PlayerState::Host
                                  : p.Status == melonDS::LAN::Player_Client     ? PlayerState::Client
                                  : p.Status == melonDS::LAN::Player_Connecting ? PlayerState::Connecting
                                                                                : PlayerState::Disconnected;
        out.push_back({std::string(p.Name, strnlen(p.Name, sizeof(p.Name))), state, p.IsLocalPlayer, p.Ping});
    }
    return out;
}

int MaxPlayers()
{
    return InLanSession ? TheLan()->GetMaxPlayers() : 0;
}

static void TickLan()
{
    if (!InLanSession)
        return;

    // Joins and leaves, by player ID.
    Seen now[16];
    for (const melonDS::LAN::Player& p : TheLan()->GetPlayerList())
        if (p.ID >= 0 && p.ID < 16)
            now[p.ID] = {std::string(p.Name, strnlen(p.Name, sizeof(p.Name))), (int)p.Status, p.IsLocalPlayer};
    const bool quiet = NowUS() < QuietUntilUS;
    for (int id = 0; id < 16; id++)
    {
        const bool was = Last[id].Status == melonDS::LAN::Player_Client || Last[id].Status == melonDS::LAN::Player_Host;
        const bool is = now[id].Status == melonDS::LAN::Player_Client || now[id].Status == melonDS::LAN::Player_Host;
        if (!was && is)
        {
            LogPrint("lan: %s %s (%s)\n", now[id].Name.c_str(), quiet ? "is there" : "joined", StatusName(now[id].Status));
            if (!quiet && !now[id].Local)
                LanNotices.push_back(TF("%s joined", now[id].Name.c_str()));
        }
        else if (was && !is && !Last[id].Local)
        {
            LogPrint("lan: %s left (%s)\n", Last[id].Name.c_str(), StatusName(now[id].Status));
            LanNotices.push_back(id == 0 && !Hosting ? std::string(T("The host left the session"))
                                                  : TF("%s left", Last[id].Name.c_str()));
        }
        Last[id] = now[id];
    }

    // The log line, once a second.
    const u64 t = NowUS();
    if (t - LastLogUS < 1000000)
        return;
    const double seconds = (t - LastLogUS) / 1e6;
    LastLogUS = t;
    std::string players;
    for (const melonDS::LAN::Player& p : TheLan()->GetPlayerList())
    {
        char one[96];
        if (p.IsLocalPlayer)
            snprintf(one, sizeof(one), "%s%.31s (%s, this one)", players.empty() ? "" : ", ", p.Name,
                     StatusName(p.Status));
        else
            snprintf(one, sizeof(one), "%s%.31s (%s, %u ms)", players.empty() ? "" : ", ", p.Name, StatusName(p.Status),
                     p.Ping);
        players += one;
    }
    const CallStats& s = Calls[(int)MPCall::Send];
    const CallStats& r = Calls[(int)MPCall::Receive];
    const CallStats& w = Calls[(int)MPCall::Replies];
    const CallStats& k = Calls[(int)MPCall::Skipped];
    // In a fast room, for the others' part of a round.
    static u64 WaitedBefore = 0;
    const u64 waited = melonDS::WMService::ThreadWaitTimeUS();
    LogPrint("lan: %s room, %s %d/%d: %s | MP calls in %.2f s: send %u (%.1f ms, max %.2f), receive %u (%.1f ms, max %.2f, "
             "%u skipped), replies %u (%.1f ms, max %.2f, %u incomplete); waited %.1f ms\n",
             KindName(), Hosting ? "host" : "client", TheLan()->GetNumPlayers(), TheLan()->GetMaxPlayers(), players.c_str(), seconds,
             s.Count, s.US / 1000.0, s.MaxUS / 1000.0, r.Count, r.US / 1000.0, r.MaxUS / 1000.0, k.Count, w.Count,
             w.US / 1000.0, w.MaxUS / 1000.0, w.Incomplete, (waited - WaitedBefore) / 1000.0);
    WaitedBefore = waited;
    // More than a frame: what the network did not let through.
    u32 netCall = 0, netGap = 0;
    TheLan()->TakeNetTimes(netCall, netGap);
    if (netCall > 16000 || netGap > 16000)
        LogPrint("lan: network thread: longest call %.1f ms, longest gap %.1f ms\n", netCall / 1000.0, netGap / 1000.0);
    for (CallStats& c : Calls)
        c = CallStats();
}

void Tick()
{
    TickInternet();
    TickLan();
}

bool TakeLanNotice(std::string& text)
{
    if (LanNotices.empty())
        return false;
    text = LanNotices.front();
    LanNotices.erase(LanNotices.begin());
    return true;
}

void NoteMPCall(MPCall call, u64 us, bool incomplete)
{
    if (!InLanSession)
        return;
    CallStats& c = Calls[(int)call];
    c.Count++;
    c.US += us;
    c.MaxUS = std::max(c.MaxUS, us);
    c.Incomplete += incomplete;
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

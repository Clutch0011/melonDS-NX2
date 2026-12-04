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

#include <algorithm>
#include <memory>
#include <stdio.h>
#include <string.h>
#include <string>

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
    }
    else if (protocol == 6 && l4len >= 20)
    {
        const u8 flags = l4[13];
        if (out && (flags & 0x12) == 0x02 && Note()) // SYN without ACK
            LogPrint("net: TCP connect to %s:%u\n", Ip4(dst).c_str(), Be16(l4 + 2));
        else if (!out && (flags & 0x04) && Note()) // RST
            LogPrint("net: TCP reset from %s:%u\n", Ip4(src).c_str(), Be16(l4));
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

void LogConnection(bool* connected)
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

bool EnsureInternet()
{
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
    LogConnection(&connected);
    if (!connected)
        Notice = InternetNotice::NotConnected;
    const u64 start = NowUS();
    DSNet().SetDriver(std::make_unique<melonDS::Net_Slirp>([](const u8* data, int len) { DSNet().RXEnqueue(data, len); }));
    Internet = true;
    Second = Session = Traffic();
    SecondStartUS = SessionStartUS = NowUS();
    Notes = 0;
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

void Tick()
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

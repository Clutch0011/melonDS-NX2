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

#include "NetProbe.h"

#include "Log.h"
#include "Network.h"
#include "Util.h"

#include "LAN.h"
#include "MPInterface.h"
#include "Net.h"

#include <algorithm>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Switch2
{

namespace
{

constexpr u16 kPort = 7063;                    // LAN discovery's (src/net/LAN.cpp)
constexpr u32 kLanDiscoveryMagic = 0x444E414C; // "LAND", LAN.cpp
constexpr size_t kStackSize = 0x10000;
constexpr int kPriority = 0x2D; // just below the main thread
constexpr int kStreamCount = 1000;
constexpr int kCostCalls = 2000;

// The round-trip packets; the PC sends them back as they are.
struct Ping
{
    char Tag[8]; // "NX2PING"
    u32 Seq;
    u32 Kind; // 0 single, 1 stream, 2 keepalive
};

u64 NowUS()
{
    return armTicksToNs(armGetSystemTick()) / 1000;
}

std::string IpText(u32 netOrder)
{
    const u8* b = reinterpret_cast<const u8*>(&netOrder);
    char s[16];
    snprintf(s, sizeof(s), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return s;
}

bool ParseIp(const std::string& text, u32& out)
{
    unsigned a, b, c, d;
    char end;
    if (sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &end) != 4 || a > 255 || b > 255 || c > 255 ||
        d > 255)
        return false;
    const u8 bytes[4] = {(u8)a, (u8)b, (u8)c, (u8)d};
    memcpy(&out, bytes, 4);
    return true;
}

sockaddr_in Address(u32 ipNetOrder, u16 port)
{
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = ipNetOrder;
    return a;
}

// A non-blocking UDP socket on port (0: any); broadcast also lets it send
// broadcasts and share the port.
int OpenUdp(u16 port, bool broadcast, const char* what)
{
    const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0)
    {
        LogPrint("net: %s: socket() failed, errno %d\n", what, errno);
        return -1;
    }
    const int on = 1;
    if (broadcast)
    {
        if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0)
            LogPrint("net: %s: SO_REUSEADDR failed, errno %d\n", what, errno);
        if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) < 0)
            LogPrint("net: %s: SO_BROADCAST failed, errno %d\n", what, errno);
    }
    sockaddr_in any = Address(htonl(INADDR_ANY), port);
    if (bind(fd, reinterpret_cast<sockaddr*>(&any), sizeof(any)) < 0)
    {
        LogPrint("net: %s: bind to port %u failed, errno %d\n", what, port, errno);
        close(fd);
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        LogPrint("net: %s: O_NONBLOCK failed, errno %d\n", what, errno);
    return fd;
}

struct Spread
{
    size_t Count = 0;
    double Avg = 0, Min = 0, Median = 0, P95 = 0, P99 = 0, Max = 0;
};

// Of values in µs, in ms when scale is 1000.
Spread SpreadOf(std::vector<u32> v, double scale)
{
    Spread s;
    s.Count = v.size();
    if (v.empty())
        return s;
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (u32 x : v)
        sum += x;
    auto at = [&](double q) { return v[std::min(v.size() - 1, (size_t)(q * (v.size() - 1) + 0.5))] / scale; };
    s.Avg = sum / v.size() / scale;
    s.Min = v.front() / scale;
    s.Median = at(0.5);
    s.P95 = at(0.95);
    s.P99 = at(0.99);
    s.Max = v.back() / scale;
    return s;
}

}

bool NetProbe::Start(const std::string& host)
{
    if (Running)
        return true;
    HostText = host;
    Quit = false;
    const int core = NextWorkerCore();
    const Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_FAILED(rc) || R_FAILED(threadStart(&Worker)))
    {
        LogPrint("net: cannot start the probe thread (0x%x)\n", rc);
        if (R_SUCCEEDED(rc))
            threadClose(&Worker);
        return false;
    }
    RegisterThread("net probe", Worker.handle, core);
    Running = true;
    Notice = 1;
    return true;
}

void NetProbe::Stop()
{
    if (!Running)
        return;
    Quit = true;
    threadWaitForExit(&Worker);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
}

bool NetProbe::TakeNotice(std::string& text)
{
    switch (Notice.exchange(0))
    {
    case 1: text = "Network probe running (about a minute); results go to melonDS.log"; return true;
    case 2: text = "Network probe: measured. Now try the HOME menu and sleep, then close the app"; return true;
    case 3: text = "Network probe: no PC answered (tools/net-echo.ps1, firewall?)"; return true;
    default: return false;
    }
}

void NetProbe::ThreadEntry(void* arg)
{
    static_cast<NetProbe*>(arg)->Run();
}

// Sleeps; false when the app is closing.
bool NetProbe::Wait(u64 us)
{
    const u64 end = NowUS() + us;
    while (!Quit)
    {
        const u64 now = NowUS();
        if (now >= end)
            return true;
        svcSleepThread(std::min<u64>(end - now, 50000) * 1000);
    }
    return false;
}

void NetProbe::LogConnection(const char* when)
{
    NifmInternetConnectionType type = (NifmInternetConnectionType)0;
    NifmInternetConnectionStatus status = (NifmInternetConnectionStatus)0;
    u32 strength = 0;
    const Result rcStatus = nifmGetInternetConnectionStatus(&type, &strength, &status);
    bool wireless = false;
    const Result rcWireless = nifmIsWirelessCommunicationEnabled(&wireless);
    u32 ip = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
    const Result rcIp = nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns1, &dns2);
    LogPrint("net: connection %s: status rc 0x%x type %d (1 Wi-Fi, 2 ethernet) strength %u status %d (4 connected); "
             "wireless %s (rc 0x%x); ip rc 0x%x %s mask %s gateway %s dns %s %s\n",
             when, rcStatus, (int)type, strength, (int)status, wireless ? "on" : "off", rcWireless, rcIp,
             IpText(ip).c_str(), IpText(mask).c_str(), IpText(gateway).c_str(), IpText(dns1).c_str(),
             IpText(dns2).c_str());
    if (R_SUCCEEDED(rcIp) && ip)
    {
        Ip = ip;
        Mask = mask;
    }
}

void NetProbe::Run()
{
    LogPrint("net: probe started (debug.net_probe); PC %s\n",
             HostText.empty() ? "to be found by broadcast" : HostText.c_str());
    if (!HostText.empty() && !ParseIp(HostText, Host))
        LogPrint("net: debug.net_probe_host \"%s\" is not an IPv4 address; looking by broadcast\n", HostText.c_str());

    // 1. The socket service (socketInitializeDefault, Network.h) and nifm.
    const SocketInitConfig* config = socketGetDefaultInitConfig();
    LogPrint("net: socket config: tcp tx %u rx %u (max %u, %u), udp tx %u rx %u, sb_efficiency %u, %u bsd "
             "sessions, service type %d\n",
             config->tcp_tx_buf_size, config->tcp_rx_buf_size, config->tcp_tx_buf_max_size,
             config->tcp_rx_buf_max_size, config->udp_tx_buf_size, config->udp_rx_buf_size, config->sb_efficiency,
             config->num_bsd_sessions, (int)config->bsd_service_type);
    if (R_FAILED(Network::AcquireSockets("the probe")))
    {
        LogPrint("net: probe stopped: no sockets\n");
        return;
    }

    const Result rcNifm = nifmInitialize(NifmServiceType_User);
    LogPrint("net: nifmInitialize(User): rc 0x%x\n", rcNifm);
    NifmRequest request = {};
    bool haveRequest = false;
    if (R_SUCCEEDED(rcNifm))
    {
        LogConnection("at start");
        const Result rcCreate = nifmCreateRequest(&request, true);
        haveRequest = R_SUCCEEDED(rcCreate);
        Result rcSubmit = 0, rcResult = 0;
        NifmRequestState state = NifmRequestState_Invalid;
        const u64 t = NowUS();
        if (haveRequest)
        {
            rcSubmit = nifmRequestSubmit(&request);
            // Not SubmitAndWait: that cannot be left when the app closes.
            while (R_SUCCEEDED(rcSubmit) && NowUS() - t < 10000000 && !Quit)
            {
                if (R_FAILED(nifmGetRequestState(&request, &state)) || state != NifmRequestState_OnHold)
                    break;
                svcSleepThread(20000000);
            }
            rcResult = nifmGetResult(&request);
        }
        LogPrint("net: nifm request: create rc 0x%x, submit rc 0x%x, state %d (2 on hold, 3 available) after %.0f "
                 "ms, result 0x%x\n",
                 rcCreate, rcSubmit, (int)state, (NowUS() - t) / 1000.0, rcResult);
        LogConnection("after the request");
    }

    // 2. What a poll of the network costs.
    if (!Quit)
        CallCost();

    // 3. Broadcasts both ways (and the PC's address, unless given).
    if (!Quit)
        Broadcasts();

    // 4. Round trips.
    if (!Quit && Host)
    {
        int fd = OpenUdp(0, false, "ping socket");
        if (fd >= 0)
        {
            u32 seq = 0;
            for (u64 idle : {2000000ull, 5000000ull, 10000000ull})
            {
                if (!Wait(idle))
                    break;
                int err = 0;
                const u32 rtt = OnePing(fd, seq++, 1000000, err);
                if (rtt == ~0u)
                    LogPrint("net: rtt after %llu s idle: no answer in 1 s%s (errno %d)\n",
                             (unsigned long long)(idle / 1000000), err ? ", send failed" : "", err);
                else
                    LogPrint("net: rtt after %llu s idle: %.2f ms\n", (unsigned long long)(idle / 1000000),
                             rtt / 1000.0);
            }
            if (!Quit)
                Stream(fd, "60 Hz", kStreamCount, 16667);
            if (!Quit)
                Stream(fd, "500 Hz", kStreamCount, 2000);
            if (!Quit)
                Scatter(fd);
            close(fd);
        }
    }
    else if (!Quit)
        LogPrint("net: no PC known: no round trips\n");

    // 5. Upstream's code: libslirp, LAN.
    if (!Quit)
        Upstream();

    // 6. Switch to Switch.
    if (!Quit)
        Ldn();

    // 7. Until the app closes.
    if (!Quit)
    {
        if (R_SUCCEEDED(rcNifm))
            LogConnection("after ldn");
        Notice = Host ? 2 : 3;
        KeepAlive();
    }

    if (haveRequest)
        nifmRequestClose(&request);
    if (R_SUCCEEDED(rcNifm))
        nifmExit();
    Network::ReleaseSockets("the probe");
    LogPrint("net: probe stopped\n");
}

void NetProbe::CallCost()
{
    const int fd = OpenUdp(0, false, "cost socket");
    if (fd < 0)
        return;
    std::vector<u32> recvUS, pollUS;
    recvUS.reserve(kCostCalls);
    pollUS.reserve(kCostCalls);
    int unexpected = 0, lastErrno = 0;
    u8 buf[64];
    for (int i = 0; i < kCostCalls; i++)
    {
        sockaddr_in from;
        socklen_t len = sizeof(from);
        const u64 t = NowUS();
        const ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &len);
        recvUS.push_back((u32)(NowUS() - t));
        if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
        {
            unexpected++;
            lastErrno = errno;
        }
    }
    for (int i = 0; i < kCostCalls; i++)
    {
        pollfd p = {fd, POLLIN, 0};
        const u64 t = NowUS();
        poll(&p, 1, 0);
        pollUS.push_back((u32)(NowUS() - t));
    }
    close(fd);
    const Spread r = SpreadOf(recvUS, 1), p = SpreadOf(pollUS, 1);
    // At 2000 calls a second, a call of x µs takes x * 2000 / 10^6 of a second.
    LogPrint("net: call cost on core %d: recvfrom (empty, EAGAIN) avg %.1f / median %.1f / p99 %.1f / max %.1f us "
             "(%d unexpected, errno %d); poll(0) avg %.1f / median %.1f / p99 %.1f / max %.1f us; at 2000 a second: "
             "recvfrom %.1f%%, poll %.1f%% of a core\n",
             (int)svcGetCurrentProcessorNumber(), r.Avg, r.Median, r.P99, r.Max, unexpected, lastErrno, p.Avg, p.Median,
             p.P99, p.Max, r.Avg * 2000 / 10000, p.Avg * 2000 / 10000);
}

void NetProbe::Broadcasts()
{
    const int fd = OpenUdp(kPort, true, "broadcast socket");
    if (fd < 0)
        return;
    const u32 limited = 0xFFFFFFFF;
    const u32 directed = (Ip && Mask && Mask != 0xFFFFFFFF) ? (Ip | ~Mask) : 0;
    struct Target
    {
        char Kind;
        u32 To;
        bool Echoed = false;
        int SendErrno = 0;
    } targets[3] = {{'L', limited}, {'D', directed}, {'U', Host}};
    int fromPcL = 0, fromPcD = 0, own = 0, other = 0;
    std::vector<u32> beaconSources;
    u32 pcSeen = 0;

    LogPrint("net: broadcast test on port %u for 4 s: to %s (limited) and %s (subnet)%s%s\n", kPort,
             IpText(limited).c_str(), directed ? IpText(directed).c_str() : "-", Host ? ", unicast to " : "",
             Host ? IpText(Host).c_str() : "");
    const u64 end = NowUS() + 4000000;
    u64 nextSend = 0;
    while (!Quit && NowUS() < end)
    {
        if (NowUS() >= nextSend)
        {
            nextSend = NowUS() + 500000;
            for (Target& t : targets)
            {
                if (!t.To)
                    continue;
                char msg[16];
                snprintf(msg, sizeof(msg), "NX2P HELLO %c", t.Kind);
                sockaddr_in to = Address(t.To, kPort);
                if (sendto(fd, msg, strlen(msg), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)) < 0 &&
                    !t.SendErrno)
                {
                    t.SendErrno = errno;
                    LogPrint("net: sendto %s (%c) failed, errno %d\n", IpText(t.To).c_str(), t.Kind, errno);
                }
            }
        }
        pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 50) <= 0)
            continue;
        for (;;)
        {
            u8 buf[256];
            sockaddr_in from;
            socklen_t len = sizeof(from);
            const ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&from), &len);
            if (n < 0)
                break;
            const u32 src = from.sin_addr.s_addr;
            if (src == Ip)
            {
                own++; // our own broadcast, looped back
                continue;
            }
            u32 magic = 0;
            if (n >= 4)
                memcpy(&magic, buf, 4);
            if (n >= 12 && !memcmp(buf, "NX2P HELLO ", 11))
            {
                for (Target& t : targets)
                    if (t.Kind == (char)buf[11] && !t.Echoed)
                    {
                        t.Echoed = true;
                        pcSeen = src;
                    }
            }
            else if (n >= 12 && !memcmp(buf, "NX2P BCAST ", 11))
            {
                (buf[11] == 'L' ? fromPcL : fromPcD)++;
                if (!pcSeen)
                    pcSeen = src;
            }
            else if (magic == kLanDiscoveryMagic && n >= 12 + 64 + 3)
            {
                if (std::find(beaconSources.begin(), beaconSources.end(), src) == beaconSources.end())
                {
                    beaconSources.push_back(src);
                    char name[65];
                    memcpy(name, buf + 12, 64);
                    name[64] = 0;
                    u32 version = 0;
                    memcpy(&version, buf + 4, 4);
                    LogPrint("net: melonDS LAN host at %s: \"%s\", %u of %u players, status %u, protocol %u\n",
                             IpText(src).c_str(), name, buf[76], buf[77], buf[78], version);
                }
            }
            else
                other++;
        }
    }
    close(fd);

    LogPrint("net: broadcast result: Switch->PC limited %s, subnet %s, unicast %s; PC->Switch limited %d, subnet %d "
             "packets; own looped back %d, other %d; melonDS LAN hosts seen %u\n",
             targets[0].Echoed ? "yes" : "no", targets[1].To ? (targets[1].Echoed ? "yes" : "no") : "-",
             targets[2].To ? (targets[2].Echoed ? "yes" : "no") : "-", fromPcL, fromPcD, own, other,
             (unsigned)beaconSources.size());
    if (!Host && pcSeen)
    {
        Host = pcSeen;
        LogPrint("net: the PC is %s (found by broadcast)\n", IpText(Host).c_str());
    }
    else if (Host && pcSeen && pcSeen != Host)
        LogPrint("net: an answer came from %s, not from %s as configured\n", IpText(pcSeen).c_str(),
                 IpText(Host).c_str());
    else if (Host && !targets[2].Echoed)
    {
        // tools/net-echo.ps1 is not running there: no round trips to wait out.
        LogPrint("net: %s did not answer\n", IpText(Host).c_str());
        Host = 0;
    }
}

// One round trip in µs, or ~0 without an answer in time.
u32 NetProbe::OnePing(int fd, u32 seq, u64 timeoutUS, int& err)
{
    Ping ping = {"NX2PING", seq, 0};
    sockaddr_in to = Address(Host, kPort);
    err = 0;
    const u64 t = NowUS();
    if (sendto(fd, &ping, sizeof(ping), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)) < 0)
    {
        err = errno;
        return ~0u;
    }
    while (!Quit && NowUS() - t < timeoutUS)
    {
        pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 50) <= 0)
            continue;
        Ping back;
        while (recv(fd, &back, sizeof(back), 0) == (ssize_t)sizeof(back))
            if (!memcmp(back.Tag, "NX2PING", 8) && back.Seq == seq)
                return (u32)(NowUS() - t);
    }
    return ~0u;
}

void NetProbe::ReadEchoes(int fd, const std::vector<u64>& sent, std::vector<u8>& got, std::vector<u32>& rtt)
{
    Ping back;
    while (recv(fd, &back, sizeof(back), 0) == (ssize_t)sizeof(back))
    {
        const u64 now = NowUS();
        if (memcmp(back.Tag, "NX2PING", 8) || back.Kind != 1 || back.Seq >= sent.size() || got[back.Seq] ||
            !sent[back.Seq])
            continue;
        got[back.Seq] = 1;
        rtt.push_back((u32)(now - sent[back.Seq]));
    }
}

// count pings, one every intervalUS, and their echoes (late ones up to 1 s
// after the last).
void NetProbe::Stream(int fd, const char* name, int count, u64 intervalUS)
{
    std::vector<u64> sent(count, 0);
    std::vector<u8> got(count, 0);
    std::vector<u32> rtt, sendUS;
    rtt.reserve(count);
    sendUS.reserve(count);
    int sendErrors = 0, lastErrno = 0;
    sockaddr_in to = Address(Host, kPort);

    const u64 start = NowUS();
    u64 lastSend = start;
    for (int i = 0; i <= count && !Quit; i++)
    {
        const u64 due = i < count ? start + i * intervalUS : NowUS() + 1000000;
        for (;;)
        {
            const u64 now = NowUS();
            if (now >= due || Quit)
                break;
            pollfd p = {fd, POLLIN, 0};
            if (poll(&p, 1, (int)std::min<u64>((due - now + 999) / 1000, 50)) > 0)
                ReadEchoes(fd, sent, got, rtt);
        }
        ReadEchoes(fd, sent, got, rtt);
        if (i == count)
            break;
        Ping ping = {"NX2PING", (u32)i, 1};
        const u64 t = NowUS();
        const ssize_t n = sendto(fd, &ping, sizeof(ping), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        lastSend = NowUS();
        sendUS.push_back((u32)(lastSend - t));
        if (n < 0)
        {
            sendErrors++;
            lastErrno = errno;
        }
        else
            sent[i] = t;
    }
    if (Quit)
        return;

    const Spread r = SpreadOf(rtt, 1000), s = SpreadOf(sendUS, 1);
    int over5 = 0, over10 = 0, over25 = 0;
    for (u32 x : rtt)
    {
        over5 += x > 5000;
        over10 += x > 10000;
        over25 += x > 25000;
    }
    const double seconds = (lastSend - start) / 1e6;
    LogPrint("net: rtt %s: %zu of %d back (%d lost, %d send errors, errno %d), sent in %.2f s; min %.2f / median "
             "%.2f / p95 %.2f / p99 %.2f / max %.2f ms; over 5 ms %d, over 10 ms %d, over 25 ms %d; sendto avg %.1f "
             "/ max %.1f us\n",
             name, r.Count, count, count - (int)r.Count - sendErrors, sendErrors, lastErrno, seconds, r.Min, r.Median,
             r.P95, r.P99, r.Max, over5, over10, over25, s.Avg, s.Max);
}

// ENet sends and receives with sendmsg/recvmsg and several pieces (its
// header, then each command): 100 pings that way, 20 ms apart.
void NetProbe::Scatter(int fd)
{
    constexpr int kCount = 100;
    sockaddr_in to = Address(Host, kPort);
    std::vector<u32> rtt;
    int sendErrors = 0, recvErrors = 0, mismatched = 0, sendErrno = 0, recvErrno = 0;
    for (int i = 0; i < kCount && !Quit; i++)
    {
        Ping ping = {"NX2PING", (u32)(100000 + i), 3};
        iovec out[2] = {{&ping, 8}, {reinterpret_cast<u8*>(&ping) + 8, sizeof(ping) - 8}};
        msghdr msg = {};
        msg.msg_name = &to;
        msg.msg_namelen = sizeof(to);
        msg.msg_iov = out;
        msg.msg_iovlen = 2;
        const u64 t = NowUS();
        if (sendmsg(fd, &msg, 0) != (ssize_t)sizeof(ping))
        {
            sendErrors++;
            sendErrno = errno;
            continue;
        }
        bool done = false;
        while (!done && !Quit && NowUS() - t < 500000)
        {
            pollfd p = {fd, POLLIN, 0};
            if (poll(&p, 1, 50) <= 0)
                continue;
            for (;;)
            {
                Ping back = {};
                iovec in[2] = {{&back, 8}, {reinterpret_cast<u8*>(&back) + 8, sizeof(back) - 8}};
                sockaddr_in from;
                msghdr rmsg = {};
                rmsg.msg_name = &from;
                rmsg.msg_namelen = sizeof(from);
                rmsg.msg_iov = in;
                rmsg.msg_iovlen = 2;
                const ssize_t n = recvmsg(fd, &rmsg, 0);
                if (n < 0)
                {
                    if (errno != EAGAIN && errno != EWOULDBLOCK)
                    {
                        recvErrors++;
                        recvErrno = errno;
                    }
                    break;
                }
                if (n == (ssize_t)sizeof(back) && !memcmp(&back, &ping, sizeof(ping)) &&
                    from.sin_addr.s_addr == Host)
                {
                    rtt.push_back((u32)(NowUS() - t));
                    done = true;
                }
                else if (n == (ssize_t)sizeof(back) && back.Kind == 3)
                    mismatched++;
            }
        }
        if (!Wait(20000))
            return;
    }
    const Spread r = SpreadOf(rtt, 1000);
    LogPrint("net: sendmsg/recvmsg in 2 pieces (as ENet): %zu of %d back, send errors %d (errno %d), receive errors %d "
             "(errno %d), %d late or mismatched; rtt median %.2f / max %.2f ms\n",
             r.Count, kCount, sendErrors, sendErrno, recvErrors, recvErrno, mismatched, r.Median, r.Max);
}

void NetProbe::Upstream()
{
    if (Network::InternetOn() || Network::LanOn())
    {
        LogPrint("net: upstream code: skipped (wireless play is on)\n");
        return;
    }
    if (GameRunning)
        LogPrint("net: upstream code: waiting until no game runs\n");
    while (GameRunning && !Quit)
        Wait(100000);
    if (Quit)
        return;

    // libslirp: made, polled as the core would (RecvCheck), freed.
    u64 t = NowUS();
    const bool slirp = Network::StartInternet();
    const double startMS = (NowUS() - t) / 1000.0;
    std::vector<u32> pollUS;
    if (slirp)
    {
        u8 frame[2048];
        for (int i = 0; i < 200; i++)
        {
            const u64 p = NowUS();
            Network::DSNet().RecvPacket(frame, 0);
            pollUS.push_back((u32)(NowUS() - p));
        }
        t = NowUS();
        Network::StopInternet();
    }
    const Spread r = SpreadOf(pollUS, 1);
    LogPrint("net: slirp: %s in %.1f ms; RecvPacket (RecvCheck: slirp's poll) avg %.1f / p99 %.1f / max %.1f us; "
             "stopped in %.1f ms\n",
             slirp ? "started" : "did not start", startMS, r.Avg, r.P99, r.Max, slirp ? (NowUS() - t) / 1000.0 : 0.0);

    // LAN: ENet up, discovery for 5 s as a joining player would.
    t = NowUS();
    if (!Network::StartLan())
    {
        LogPrint("net: LAN: did not start\n");
        return;
    }
    melonDS::LAN& lan = static_cast<melonDS::LAN&>(melonDS::MPInterface::Get());
    const bool discovery = lan.StartDiscovery();
    LogPrint("net: LAN: started in %.1f ms, discovery %s\n", (NowUS() - t) / 1000.0,
             discovery ? "listening on 7063" : "did not start");
    if (discovery)
    {
        const u64 end = NowUS() + 5000000;
        std::vector<u32> processUS;
        while (!Quit && NowUS() < end)
        {
            const u64 p = NowUS();
            lan.Process();
            processUS.push_back((u32)(NowUS() - p));
            Wait(16667);
        }
        const auto hosts = lan.GetDiscoveryList();
        const Spread pr = SpreadOf(processUS, 1);
        LogPrint("net: LAN: %zu host(s) heard in 5 s; Process() avg %.1f / max %.1f us\n", hosts.size(), pr.Avg,
                 pr.Max);
        for (const auto& [ip, host] : hosts)
            LogPrint("net: LAN host %s: \"%s\", %u of %u players, status %u\n", IpText(htonl(ip)).c_str(),
                     host.SessionName, host.NumPlayers, host.MaxPlayers, host.Status);
        lan.EndDiscovery();
    }
    Network::StopLan();
}

void NetProbe::Ldn()
{
    Result rc = ldnInitialize(LdnServiceType_User);
    LogPrint("net: ldnInitialize(User): rc 0x%x\n", rc);
    if (R_FAILED(rc))
        return;
    LdnState state = LdnState_None;
    ldnGetState(&state);
    rc = ldnOpenAccessPoint();
    LdnState opened = LdnState_None;
    ldnGetState(&opened);
    LogPrint("net: ldn state %d; OpenAccessPoint rc 0x%x, state %d\n", (int)state, rc, (int)opened);
    if (R_SUCCEEDED(rc))
    {
        LdnSecurityConfig security = {};
        security.security_mode = LdnSecurityMode_Product;
        security.passphrase_size = 16;
        memcpy(security.passphrase, "melonDS-NX2-test", 16);
        LdnUserConfig user = {};
        strcpy(user.user_name, "NX2 probe");
        LdnNetworkConfig network = {};
        network.intent_id.local_communication_id = -1; // the NACP's (none for homebrew)
        network.node_count_max = 2;
        const u64 t = NowUS();
        rc = ldnCreateNetwork(&security, &user, &network);
        LogPrint("net: ldnCreateNetwork: rc 0x%x in %.0f ms\n", rc, (NowUS() - t) / 1000.0);
        if (R_SUCCEEDED(rc))
        {
            LdnIpv4Address address = {};
            LdnSubnetMask mask = {};
            const Result rcIp = ldnGetIpv4Address(&address, &mask);
            LdnNetworkInfo info = {};
            const Result rcInfo = ldnGetNetworkInfo(&info);
            LogPrint("net: ldn network: ip rc 0x%x %s mask %s; info rc 0x%x channel %d, local communication id "
                     "0x%llx, ssid \"%s\"\n",
                     rcIp, IpText(htonl(address.addr)).c_str(), IpText(htonl(mask.mask)).c_str(), rcInfo,
                     info.common.channel, (unsigned long long)info.network_id.intent_id.local_communication_id,
                     info.common.ssid.str);
            LogPrint("net: ldnDestroyNetwork: rc 0x%x\n", ldnDestroyNetwork());
        }
        LogPrint("net: ldnCloseAccessPoint: rc 0x%x\n", ldnCloseAccessPoint());
    }
    ldnExit();
}

void NetProbe::KeepAlive()
{
    LogPrint("net: keepalive: %s every second until the app closes (HOME menu and sleep test)\n",
             Host ? "a ping to the PC" : "the connection's status");
    int fd = Host ? OpenUdp(0, false, "keepalive socket") : -1;
    u32 seq = 0;
    int lastState = -1; // 0 answered, 1 no answer, 2 send failed, 3 no socket
    u64 lastLoop = NowUS(), lastSummary = NowUS();
    u32 answered = 0, lost = 0, failed = 0;
    std::vector<u32> rtts;
    while (!Quit)
    {
        const u64 loop = NowUS();
        if (loop - lastLoop > 3000000)
            LogPrint("net: keepalive: the thread stood still %.1f s (HOME menu or sleep)\n",
                     (loop - lastLoop - 1000000) / 1e6);
        lastLoop = loop;

        int state = 3, err = 0;
        u32 rtt = ~0u;
        if (Host && fd < 0)
        {
            fd = OpenUdp(0, false, "keepalive socket");
            if (fd >= 0)
                LogPrint("net: keepalive: socket opened again\n");
        }
        if (fd >= 0)
        {
            rtt = OnePing(fd, seq++, 900000, err);
            state = rtt != ~0u ? 0 : err ? 2 : 1;
            if (state == 2)
            {
                // The socket may be dead after sleep: a new one next time.
                close(fd);
                fd = -1;
            }
        }
        answered += state == 0;
        lost += state == 1;
        failed += state == 2;
        if (state == 0)
            rtts.push_back(rtt);
        if (state != lastState)
        {
            static const char* const kNames[] = {"answered", "no answer", "send failed", "no socket"};
            LogPrint("net: keepalive: %s (seq %u, rtt %.2f ms, errno %d)\n", kNames[state], seq,
                     state == 0 ? rtt / 1000.0 : 0.0, err);
            LogConnection("now");
            lastState = state;
        }
        if (NowUS() - lastSummary >= 30000000)
        {
            const Spread r = SpreadOf(rtts, 1000);
            LogPrint("net: keepalive last 30 s: %u answered, %u lost, %u send failed; rtt median %.2f / max %.2f ms\n",
                     answered, lost, failed, r.Median, r.Max);
            answered = lost = failed = 0;
            rtts.clear();
            lastSummary = NowUS();
        }
        const u64 spent = NowUS() - loop;
        if (spent < 1000000 && !Wait(1000000 - spent))
            break;
    }
    if (fd >= 0)
        close(fd);
}

}

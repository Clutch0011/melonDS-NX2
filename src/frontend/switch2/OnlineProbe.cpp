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

#include "OnlineProbe.h"

#include "Http.h"
#include "Log.h"
#include "Util.h"

#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Switch2
{

namespace
{

constexpr size_t kStackSize = 0x40000; // curl
constexpr int kPriority = 0x2D;        // just below the main thread

// A release that stays as it is, to compare with.
constexpr const char* kFileUrl =
    "https://github.com/Clutch0011/melonDS-NX2/releases/download/v4.1/melonDS-NX2.nro";
constexpr u64 kFileSize = 21616166;
constexpr const char* kFileSha256 = "2c249ccc6748cdfddd607560521454e52b6d655d536dffc3f353e2ee019ad6ca";

long long SizeOf(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? (long long)st.st_size : -1;
}

void LogResponse(const char* what, const Http::Response& r)
{
    if (r.Curl != 0)
        LogPrint("online: %s: FAILED, curl %d: %s (after %.0f ms)\n", what, r.Curl, r.Error.c_str(), r.TotalMS);
    else
        LogPrint("online: %s: HTTP %ld, %llu bytes; dns %.0f, connect %.0f, tls %.0f, first byte %.0f, total %.0f ms, "
                 "%ld redirects\n",
                 what, r.Status, (unsigned long long)r.Bytes, r.DnsMS, r.ConnectMS, r.TlsMS, r.FirstByteMS, r.TotalMS,
                 r.Redirects);
}

void LogTrace(const char* text)
{
    LogPrint("online:   curl: %s\n", text);
}

}

bool OnlineProbe::Start(const std::string& nroPath)
{
    if (Running)
        return true;
    NroPath = nroPath;
    Quit.Reset();
    Done = false;
    const int core = NextWorkerCore();
    const Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_FAILED(rc) || R_FAILED(threadStart(&Worker)))
    {
        LogPrint("online: cannot start the probe thread (0x%x)\n", rc);
        if (R_SUCCEEDED(rc))
            threadClose(&Worker);
        return false;
    }
    RegisterThread("online probe", Worker.handle, core);
    Running = true;
    Notice = 1;
    return true;
}

void OnlineProbe::Stop()
{
    if (!Running)
        return;
    const u64 start = TimeUS();
    Quit.Cancel();
    threadWaitForExit(&Worker);
    LogPrint("online: probe thread ended in %.1f ms\n", (TimeUS() - start) / 1000.0);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
}

bool OnlineProbe::TakeNotice(std::string& text)
{
    switch (Notice.exchange(0))
    {
    case 1: text = "Online probe running; results go to melonDS.log"; return true;
    case 2: text = "Online probe: downloading a release file"; return true;
    default: return false;
    }
}

bool OnlineProbe::TakeMainPart()
{
    if (!Done || MainPartTaken)
        return false;
    MainPartTaken = true;
    return true;
}

void OnlineProbe::ThreadEntry(void* arg)
{
    OnlineProbe* probe = static_cast<OnlineProbe*>(arg);
    probe->Run();
    probe->Done = true;
}

void OnlineProbe::Run()
{
    LogPrint("online: probe started (debug.online_probe), as \"%s\"\n", Http::UserAgent().c_str());
    {
        Http::Client client;
        Certificates();
        if (!Quit.Cancelled())
            Requests(client);
        if (!Quit.Cancelled())
            BadCertificates(client);
        if (!Quit.Cancelled())
        {
            Notice = 2;
            Download(client);
        }
    }
    if (!Quit.Cancelled())
        MoveNro();
    LogPrint("online: the thread's part is done\n");
}

void OnlineProbe::Certificates()
{
    const Result rcInit = sslInitialize(1); // on top of curl's
    if (R_FAILED(rcInit))
    {
        LogPrint("online: sslInitialize: rc 0x%x\n", rcInit);
        return;
    }
    static const struct { u32 Id; const char* Name; } kRoots[] = {
        {SslCaCertificateId_USERTrustEccCertificationAuthority, "USERTrust ECC (github.com)"},
        {SslCaCertificateId_ISRGRootX10, "ISRG X1 (api.github.com, release files)"},
        {SslCaCertificateId_GTSRootR4, "GTS R4 (retroachievements.org)"},
        {SslCaCertificateId_GlobalSignRootCA, "GlobalSign (retroachievements.org)"},
    };
    for (const auto& root : kRoots)
    {
        u32 id = root.Id, size = 0, total = 0;
        Result rc = sslGetCertificateBufSize(&id, 1, &size);
        if (R_FAILED(rc) || size < sizeof(SslBuiltInCertificateInfo))
        {
            LogPrint("online: root %s: not there (rc 0x%x, size %u)\n", root.Name, rc, size);
            continue;
        }
        const u32 room = (size + 0xFFF) & ~0xFFFu;
        void* buffer = memalign(0x1000, room);
        if (!buffer)
            continue;
        memset(buffer, 0, room);
        rc = sslGetCertificates(buffer, size, &id, 1, &total);
        const auto* info = static_cast<const SslBuiltInCertificateInfo*>(buffer);
        LogPrint("online: root %s: rc 0x%x, status %d (1 trusted), %llu bytes\n", root.Name, rc,
                 R_SUCCEEDED(rc) ? (int)info->status : -1,
                 R_SUCCEEDED(rc) ? (unsigned long long)info->cert_size : 0ull);
        free(buffer);
    }
    sslExit();
}

void OnlineProbe::Requests(Http::Client& client)
{
    Http::Request request;
    Http::Response response;
    request.Cancel = &Quit;
    request.Trace = LogTrace;

    request.Url = "https://api.github.com/repos/Clutch0011/melonDS-NX2/releases?per_page=30";
    request.Headers = {"Accept: application/vnd.github+json", "X-GitHub-Api-Version: 2022-11-28"};
    client.Perform(request, response);
    LogResponse("GitHub releases", response);
    LogPrint("online:   %zu bytes unpacked, encoding \"%s\", rate limit %s of %s left, etag %s\n",
             response.Body.size(), response.Header("content-encoding").c_str(),
             response.Header("x-ratelimit-remaining").c_str(), response.Header("x-ratelimit-limit").c_str(),
             response.Header("etag").c_str());
    if (Quit.Cancelled())
        return;
    request.Trace = nullptr;
    client.Perform(request, response);
    LogResponse("GitHub releases, same connection", response);
    if (Quit.Cancelled())
        return;

    // Which game a ROM hash belongs to: needs no account. This hash is none.
    request.Trace = LogTrace;
    request.Url = "https://retroachievements.org/dorequest.php";
    request.Headers.clear();
    request.IsPost = true;
    request.PostData = "r=gameid&m=00000000000000000000000000000000";
    client.Perform(request, response);
    LogResponse("RetroAchievements question", response);
    LogPrint("online:   answer: %.200s\n", response.Body.c_str());
    request.Trace = nullptr;
    for (int i = 0; i < 3 && !Quit.Cancelled(); i++)
    {
        svcSleepThread(500'000'000);
        client.Perform(request, response);
        LogResponse("RetroAchievements question, same connection", response);
    }
    if (Quit.Cancelled())
        return;

    request.IsPost = false;
    request.PostData.clear();
    request.Url = "https://media.retroachievements.org/Badge/00000.png";
    client.Perform(request, response);
    LogResponse("RetroAchievements badge", response);
    LogPrint("online:   %s a PNG\n", response.Body.compare(0, 4, "\x89PNG") == 0 ? "is" : "is NOT");
}

void OnlineProbe::BadCertificates(Http::Client& client)
{
    for (const char* host : {"expired.badssl.com", "wrong.host.badssl.com", "self-signed.badssl.com",
                             "untrusted-root.badssl.com"})
    {
        if (Quit.Cancelled())
            return;
        Http::Request request;
        Http::Response response;
        request.Cancel = &Quit;
        request.Url = std::string("https://") + host + "/";
        client.Perform(request, response);
        LogPrint("online: bad certificate %s: %s (curl %d: %s)\n", host,
                 response.Status ? "ACCEPTED, must not be" : "no connection", response.Curl, response.Error.c_str());
    }
}

void OnlineProbe::Download(Http::Client& client)
{
    const std::string path = DataPath("online-probe.tmp");
    for (const bool toCard : {false, true})
    {
        if (Quit.Cancelled())
            break;
        FILE* file = toCard ? fopen(path.c_str(), "wb") : nullptr;
        if (toCard && !file)
        {
            LogPrint("online: download: cannot write %s, errno %d\n", path.c_str(), errno);
            break;
        }
        Sha256Context hash;
        sha256ContextCreate(&hash);
        u64 hashUS = 0, writeUS = 0, pieces = 0, largest = 0;

        Http::Request request;
        Http::Response response;
        request.Cancel = &Quit;
        request.Url = kFileUrl;
        request.MaxBytes = kFileSize;
        request.Write = [&](const void* data, size_t length) {
            u64 t = TimeUS();
            sha256ContextUpdate(&hash, data, length);
            hashUS += TimeUS() - t;
            pieces++;
            if (length > largest)
                largest = length;
            if (!file)
                return true;
            t = TimeUS();
            const bool ok = fwrite(data, 1, length, file) == length;
            writeUS += TimeUS() - t;
            return ok;
        };
        client.Perform(request, response);
        if (file)
        {
            const u64 t = TimeUS();
            const bool flushed = fflush(file) == 0 && fsync(fileno(file)) == 0;
            const bool closed = fclose(file) == 0;
            writeUS += TimeUS() - t;
            LogPrint("online: download: flush %s, close %s, size on the card %lld\n", flushed ? "ok" : "FAILED",
                     closed ? "ok" : "FAILED", SizeOf(path));
        }
        u8 digest[SHA256_HASH_SIZE];
        sha256ContextGetHash(&hash, digest);
        char text[2 * SHA256_HASH_SIZE + 1];
        for (int i = 0; i < SHA256_HASH_SIZE; i++)
            snprintf(text + 2 * i, 3, "%02x", digest[i]);
        LogResponse(toCard ? "download to the card" : "download to memory", response);
        LogPrint("online:   SHA-256 %s; %.2f MB/s, hash %.0f ms, card %.0f ms, %llu pieces, largest %llu\n",
                 strcmp(text, kFileSha256) == 0 ? "matches" : "DOES NOT MATCH",
                 response.TotalMS > 0 ? response.Bytes / response.TotalMS / 1000.0 : 0.0, hashUS / 1000.0,
                 writeUS / 1000.0, (unsigned long long)pieces, (unsigned long long)largest);
    }
    remove(path.c_str());
}

void OnlineProbe::MoveNro()
{
    if (NroPath.empty() || SizeOf(NroPath) < 0)
    {
        LogPrint("online: own .nro \"%s\" not found\n", NroPath.c_str());
        return;
    }
    // Still an .nro, so that the homebrew menu shows it if this is cut off.
    const size_t dot = NroPath.rfind(".nro");
    if (dot == std::string::npos || dot + 4 != NroPath.size())
    {
        LogPrint("online: own file \"%s\" is not an .nro\n", NroPath.c_str());
        return;
    }
    const std::string aside = NroPath.substr(0, dot) + ".old.nro";
    if (SizeOf(aside) >= 0)
    {
        LogPrint("online: %s is there already, not touched\n", aside.c_str());
        return;
    }
    const long long size = SizeOf(NroPath);
    u64 t = TimeUS();
    if (rename(NroPath.c_str(), aside.c_str()) != 0)
    {
        LogPrint("online: own .nro cannot be moved, errno %d\n", errno);
        return;
    }
    const u64 awayUS = TimeUS() - t;
    const bool gone = SizeOf(NroPath) < 0 && SizeOf(aside) == size;
    t = TimeUS();
    int tries = 1;
    while (rename(aside.c_str(), NroPath.c_str()) != 0 && tries < 5)
    {
        LogPrint("online: own .nro cannot be moved back, errno %d\n", errno);
        svcSleepThread(200'000'000);
        tries++;
    }
    LogPrint("online: own .nro moved aside (%.1f ms, %s) and back (%.1f ms, %d tries): %s, %lld bytes\n",
             awayUS / 1000.0, gone ? "gone as expected" : "STILL THERE", (TimeUS() - t) / 1000.0, tries,
             SizeOf(NroPath) == size ? "in place" : "NOT IN PLACE", SizeOf(NroPath));
}

void OnlineProbe::Keyboard()
{
    for (const bool password : {false, true})
    {
        SwkbdConfig keyboard;
        const u64 start = TimeUS();
        const Result rcCreate = swkbdCreate(&keyboard, 0);
        if (R_FAILED(rcCreate))
        {
            LogPrint("online: keyboard: swkbdCreate rc 0x%x\n", rcCreate);
            return;
        }
        if (password)
            swkbdConfigMakePresetPassword(&keyboard);
        else
            swkbdConfigMakePresetDefault(&keyboard);
        swkbdConfigSetHeaderText(&keyboard, password ? "Test 2 of 2: as for a password" : "Test 1 of 2");
        swkbdConfigSetGuideText(&keyboard, "Type anything, not a real password");
        swkbdConfigSetStringLenMax(&keyboard, 64);
        char text[64 * 4 + 1] = {};
        const Result rc = swkbdShow(&keyboard, text, sizeof(text));
        swkbdClose(&keyboard);
        LogPrint("online: keyboard%s: rc 0x%x, %zu bytes typed, up for %.1f s\n", password ? " (password)" : "", rc,
                 strlen(text), (TimeUS() - start) / 1000000.0);
        memset(text, 0, sizeof(text));
    }
}

bool OnlineProbe::PrepareRestart()
{
    if (!envHasNextLoad())
    {
        LogPrint("online: restart: the loader does not take a next program\n");
        return false;
    }
    if (NroPath.empty())
        return false;
    const std::string arguments = "\"" + NroPath + "\" " + kRestartArgument;
    const Result rc = envSetNextLoad(NroPath.c_str(), arguments.c_str());
    LogPrint("online: restart: envSetNextLoad(%s): rc 0x%x\n", NroPath.c_str(), rc);
    return R_SUCCEEDED(rc);
}

}

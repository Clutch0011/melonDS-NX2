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

#include "ReleaseFeed.h"

#include "Json.h"
#include "Log.h"
#include "Network.h"
#include "Util.h"

#include <algorithm>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

namespace Switch2
{

namespace
{

constexpr const char* kUrl = "https://api.github.com/repos/Clutch0011/melonDS-NX2/releases?per_page=30";
constexpr const char* kFileName = "melonDS-NX2.nro";
// GitHub answers 60 requests an hour from one address.
constexpr u64 kFreshMS = 10 * 60 * 1000;

constexpr size_t kStackSize = 0x40000; // curl
constexpr int kPriority = 0x3B;        // as the save writer: below every emulation thread

// The cache file: this line, the ETag's, then GitHub's answer as it came.
constexpr const char* kCacheName = "releases.cache";
constexpr const char* kCacheHead = "melonDS NX2 releases 1";

// "2026-12-26T11:41:28Z"; 0 for anything else.
u64 ParseTime(const std::string& text)
{
    int year, month, day, hour, minute, second;
    char zone = 0;
    if (sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%c", &year, &month, &day, &hour, &minute, &second, &zone) != 7 ||
        zone != 'Z' || year < 1970 || month < 1 || month > 12 || day < 1 || day > 31)
        return 0;
    // Days since 1970-01-01, with years that begin in March.
    const int y = month <= 2 ? year - 1 : year;
    const int era = y / 400, inEra = y - era * 400;
    const int inYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const s64 days = era * 146097LL + inEra * 365 + inEra / 4 - inEra / 100 + inYear - 719468;
    return (u64)(days * 86400 + hour * 3600 + minute * 60 + second);
}

}

ReleaseFeed::ReleaseFeed()
{
    mutexInit(&Lock);
}

bool ReleaseFeed::Parse(const std::string& json, ReleaseList& out)
{
    out.clear();
    Json root;
    if (!Json::Parse(json, root) || root.Kind() != Json::Type::Array)
        return false;
    for (const Json& r : root.Items())
    {
        const std::string& tag = r["tag_name"].Text();
        if (tag.empty() || r["draft"].True())
            continue;
        Release release;
        const bool v = tag.size() > 1 && (tag[0] == 'v' || tag[0] == 'V') && isdigit((unsigned char)tag[1]);
        release.Version = v ? tag.substr(1) : tag;
        release.Published = ParseTime(r["published_at"].Text());
        release.Prerelease = r["prerelease"].True();
        release.Notes = r["body"].Text();
        for (const Json& asset : r["assets"].Items())
        {
            if (asset["name"].Text() != kFileName)
                continue;
            release.FileUrl = asset["browser_download_url"].Text();
            release.FileSize = (u64)std::max(0.0, asset["size"].Number());
            const std::string& digest = asset["digest"].Text();
            if (digest.compare(0, 7, "sha256:") == 0)
                release.FileSha256 = digest.substr(7);
        }
        out.push_back(std::move(release));
    }
    // GitHub's order is that of the tags' commits.
    std::stable_sort(out.begin(), out.end(),
                     [](const Release& a, const Release& b) { return a.Published > b.Published; });
    return true;
}

void ReleaseFeed::Refresh(bool again)
{
    if (Busy)
        return;
    mutexLock(&Lock);
    const bool fresh = CheckedMS && Last == Problem::None && TimeMS() - CheckedMS < kFreshMS;
    mutexUnlock(&Lock);
    if (fresh && !again)
        return;

    Stop(); // the thread of the last time, which is done
    Cancel.Reset();
    Busy = true;
    const int core = BackgroundCore();
    Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&Worker)))
        threadClose(&Worker);
    if (R_FAILED(rc))
    {
        LogPrint("releases: cannot start the thread (0x%x)\n", rc);
        mutexLock(&Lock);
        Busy = false;
        Last = Problem::NoAnswer;
        mutexUnlock(&Lock);
        return;
    }
    RegisterThread("releases", Worker.handle, core);
    Running = true;
}

void ReleaseFeed::Stop()
{
    if (!Running)
        return;
    const u64 start = TimeUS();
    const bool busy = Busy;
    // Again every 50 ms: a cancel that comes just before the DNS lookup it
    // is for may have no effect.
    do
        Cancel.Cancel();
    while (waitSingleHandle(Worker.handle, 50'000'000) == KERNELRESULT(TimedOut));
    threadWaitForExit(&Worker);
    if (busy)
        LogPrint("releases: stopped while asking, in %.1f ms\n", (TimeUS() - start) / 1000.0);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
}

ReleaseFeed::View ReleaseFeed::Look()
{
    View view;
    mutexLock(&Lock);
    view.List = List;
    view.Failed = Last;
    view.Generation = Generation;
    view.Loading = Busy;
    mutexUnlock(&Lock);
    return view;
}

void ReleaseFeed::ThreadEntry(void* arg)
{
    static_cast<ReleaseFeed*>(arg)->Run();
}

void ReleaseFeed::Run()
{
    if (!CacheRead)
        LoadCache();
    CacheRead = true;
    const Problem problem = Ask();
    mutexLock(&Lock);
    Last = problem;
    if (problem == Problem::None)
        CheckedMS = TimeMS();
    Busy = false;
    mutexUnlock(&Lock);
}

void ReleaseFeed::Publish(ReleaseList&& list)
{
    auto shared = std::make_shared<const ReleaseList>(std::move(list));
    mutexLock(&Lock);
    List = std::move(shared);
    Generation++;
    mutexUnlock(&Lock);
}

void ReleaseFeed::LoadCache()
{
    FILE* f = fopen(DataPath(kCacheName).c_str(), "rb");
    if (!f)
        return;
    std::string text;
    char piece[4096];
    for (size_t got; text.size() < 8 * 1024 * 1024 && (got = fread(piece, 1, sizeof(piece), f)) > 0;)
        text.append(piece, got);
    fclose(f);

    // One that was cut off while it was written is no JSON: it is then as
    // if there were none.
    const size_t head = text.find('\n');
    const size_t tag = head == std::string::npos ? head : text.find('\n', head + 1);
    ReleaseList list;
    if (tag == std::string::npos || text.compare(0, head, kCacheHead) != 0 || !Parse(text.substr(tag + 1), list))
    {
        LogPrint("releases: %s cannot be used (%zu bytes)\n", kCacheName, text.size());
        return;
    }
    ETag = text.substr(head + 1, tag - head - 1);
    LogPrint("releases: %zu in %s\n", list.size(), kCacheName);
    Publish(std::move(list));
}

void ReleaseFeed::SaveCache(const std::string& body)
{
    FILE* f = fopen(DataPath(kCacheName).c_str(), "wb");
    if (!f)
        return;
    const std::string head = std::string(kCacheHead) + "\n" + ETag + "\n";
    const bool ok = fwrite(head.data(), 1, head.size(), f) == head.size() &&
                    fwrite(body.data(), 1, body.size(), f) == body.size();
    if (fclose(f) != 0 || !ok)
        LogPrint("releases: %s could not be written\n", kCacheName);
}

ReleaseFeed::Problem ReleaseFeed::Ask()
{
    if (!Network::MayBeOnline())
    {
        LogPrint("releases: the Switch is offline\n");
        return Problem::Offline;
    }

    Http::Client client;
    Http::Request request;
    Http::Response response;
    request.Url = kUrl;
    request.Headers = {"Accept: application/vnd.github+json", "X-GitHub-Api-Version: 2022-11-28"};
    if (!ETag.empty())
        request.Headers.push_back("If-None-Match: " + ETag);
    request.Cancel = &Cancel;
    client.Perform(request, response);

    if (response.Curl != 0)
    {
        LogPrint("releases: no answer: curl %d, %s (after %.0f ms)\n", response.Curl, response.Error.c_str(),
                 response.TotalMS);
        return Problem::NoAnswer;
    }
    LogPrint("releases: HTTP %ld, %llu bytes in %.0f ms, %s requests left\n", response.Status,
             (unsigned long long)response.Bytes, response.TotalMS, response.Header("x-ratelimit-remaining").c_str());
    if (response.Status == 304)
        return Problem::None;
    if (response.Status == 429 || (response.Status == 403 && response.Header("x-ratelimit-remaining") == "0"))
        return Problem::TooMany;
    ReleaseList list;
    if (!response.Ok() || !Parse(response.Body, list))
        return Problem::BadAnswer;
    ETag = response.Header("etag");
    Publish(std::move(list));
    SaveCache(response.Body);
    return Problem::None;
}

}

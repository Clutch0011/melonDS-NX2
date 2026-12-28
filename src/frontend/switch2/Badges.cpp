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

#include "Badges.h"

#include <algorithm>

#include <stdio.h>
#include <string.h>

#include "Log.h"
#include "Network.h"
#include "SafeFile.h"
#include "Util.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 1024
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "third_party/stb_image.h"
#pragma GCC diagnostic pop

namespace Switch2
{

namespace
{

constexpr size_t kStackSize = 0x40000; // curl
constexpr int kPriority = 0x3B;        // as Achievements
constexpr u64 kIdleNS = 30'000'000'000; // the connection closes after this long without a request
constexpr u64 kMaxBytes = 512 * 1024;
constexpr u64 kAgainMS = 30'000; // a picture that did not come may be asked for again

constexpr size_t kAtOnce = 4;    // of those to be shown now
constexpr size_t kInAdvance = 2; // of Fetch's: a game is running
constexpr u64 kNowMS = 100;      // asked for this long before the latest: on the screen as well
constexpr int kStepMS = 50;      // the longest wait for the server without a look at the queue

constexpr u64 kWriteNS = 3'000'000'000; // the file is written when nothing was asked for this long
constexpr size_t kMaxStored = 32 * 1024 * 1024; // of one game; the largest have some 10 MB

// The file: this, then each picture as the length of its name (u16) and of
// the PNG (u32), the name, the PNG.
constexpr char kFileHead[8] = {'N', 'X', '2', 'B', 1, 0, 0, 0};

std::string NameOf(const std::string& url)
{
    return url.substr(url.rfind('/') + 1);
}

}

Badges::Badges()
{
    mutexInit(&Lock);
    condvarInit(&Wake);
}

std::shared_ptr<const Badges::Picture> Badges::Get(const std::string& url)
{
    auto picture = std::make_shared<Picture>();
    picture->Failed = true; // until it is asked for
    if (url.empty())
        return picture;
    Entry& kept = Kept[url];
    picture->WantedMS = TimeMS();
    if (kept.Image && (!kept.Image->Failed || TimeMS() - kept.AskedAtMS < kAgainMS))
    {
        kept.Image->WantedMS = TimeMS();
        return kept.Image;
    }
    kept = {picture, TimeMS()};
    if (!StartWorker())
        return picture;
    picture->Failed = false;
    mutexLock(&Lock);
    Queue.push_back({url, picture});
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
    return picture;
}

void Badges::Open(const std::string& file)
{
    if (file == Opened)
        return;
    Opened = file;
    Forget();
    mutexLock(&Lock);
    for (const Job& job : Queue)
        if (job.Out)
            job.Out->Failed = true;
    Queue.clear();
    Later.clear();
    LaterOf++;
    Queue.push_back({file, nullptr}); // when the thread runs
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
}

void Badges::Fetch(std::vector<std::string> urls)
{
    if (urls.empty() || !StartWorker())
        return;
    mutexLock(&Lock);
    Later.assign(std::make_move_iterator(urls.begin()), std::make_move_iterator(urls.end()));
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
}

bool Badges::StartWorker()
{
    if (Running)
        return true;
    Cancel.Reset();
    Quit = false;
    const int core = BackgroundCore();
    Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&Worker)))
        threadClose(&Worker);
    if (R_FAILED(rc))
    {
        LogPrint("badges: cannot start the thread (0x%x)\n", rc);
        return false;
    }
    RegisterThread("badges", Worker.handle, core);
    Running = true;
    return true;
}

void Badges::Stop()
{
    if (!Running)
        return;
    mutexLock(&Lock);
    Quit = true;
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
    // Again every 50 ms, as in Achievements::StopWorker.
    do
        Cancel.Cancel();
    while (waitSingleHandle(Worker.handle, 50'000'000) == KERNELRESULT(TimedOut));
    threadWaitForExit(&Worker);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
    Queue.clear();
    Later.clear();
    Opened.clear();
    Forget();
}

void Badges::ThreadEntry(void* arg)
{
    static_cast<Badges*>(arg)->Run();
}

Badges::Job Badges::TakeWanted()
{
    u64 latest = 0;
    for (const Job& job : Queue)
        latest = std::max(latest, job.Out->WantedMS.load());
    // In the order of the list, where they are asked for in the same frame.
    const auto at = std::find_if(Queue.begin(), Queue.end(),
                                 [&](const Job& job) { return job.Out->WantedMS + kNowMS >= latest; });
    Job job = std::move(*at);
    Queue.erase(at);
    return job;
}

void Badges::Run()
{
    u64 fetchedAt = 0; // since when
    Fetched = 0;
    mutexLock(&Lock);
    while (!Quit)
    {
        // Another game's file: before anything of that game.
        if (!Queue.empty() && !Queue.front().Out)
        {
            const std::string file = std::move(Queue.front().Url);
            Queue.pop_front();
            mutexUnlock(&Lock);
            DropLoading();
            ReadStored(file);
            mutexLock(&Lock);
            continue;
        }
        if (!Queue.empty() && Under.size() < kAtOnce)
        {
            const Job job = TakeWanted();
            mutexUnlock(&Lock);
            Begin(job.Url, job.Out);
            mutexLock(&Lock);
            continue;
        }
        const u32 of = LaterOf;
        if (Queue.empty() && !Later.empty() && Under.size() < kInAdvance)
        {
            const std::string url = std::move(Later.front());
            Later.pop_front();
            mutexUnlock(&Lock);
            if (!fetchedAt)
                fetchedAt = TimeMS();
            const bool goesOn = Begin(url, nullptr);
            mutexLock(&Lock);
            if (!goesOn && of == LaterOf)
                Later.clear();
            continue;
        }
        if (!Under.empty())
        {
            mutexUnlock(&Lock);
            const bool goesOn = Step();
            mutexLock(&Lock);
            if (!goesOn && of == LaterOf)
                Later.clear();
            continue;
        }

        if (Fetched)
            LogPrint("badges: got %d for the card in %.1f s\n", Fetched, (TimeMS() - fetchedAt) / 1000.0);
        fetchedAt = 0;
        Fetched = 0;
        if (!Changed && !Server)
            condvarWait(&Wake, &Lock);
        else if (R_FAILED(condvarWaitTimeout(&Wake, &Lock, Changed ? kWriteNS : kIdleNS)) && Queue.empty() &&
                 Later.empty() && !Quit)
        {
            mutexUnlock(&Lock);
            if (Changed)
                WriteStored();
            else
                Server.reset();
            mutexLock(&Lock);
        }
    }
    mutexUnlock(&Lock);
    DropLoading();
    Server.reset();
    if (Changed)
        WriteStored();
    Stored.clear();
    StoredBytes = 0;
    File.clear();
}

bool Badges::Begin(const std::string& url, const std::shared_ptr<Picture>& out)
{
    const auto at = Stored.find(NameOf(url));
    if (out)
    {
        if (at != Stored.end() && Decode(at->second, *out))
            return true;
    }
    else if (at != Stored.end())
        return true;
    else if (File.empty() || StoredBytes > kMaxStored)
        return false;

    for (Loading& loading : Under)
    {
        if (loading.Url != url)
            continue;
        if (out)
            loading.Out.push_back(out);
        return true;
    }
    if (!Network::MayBeOnline())
    {
        if (out)
            out->Failed = true;
        return false;
    }
    if (!Server)
        Server = std::make_unique<Http::Group>();
    Http::Request request;
    request.Url = url;
    request.MaxBytes = kMaxBytes;
    request.Cancel = &Cancel;
    Server->Start(std::move(request));
    Under.push_back({url, {}});
    if (out)
        Under.back().Out.push_back(out);
    return true;
}

bool Badges::Step()
{
    bool goesOn = true;
    for (Http::Group::Done& done : Server->Step(kStepMS))
    {
        const auto at = std::find_if(Under.begin(), Under.end(), [&](const Loading& l) { return l.Url == done.Url; });
        if (at == Under.end())
            continue;
        Loading loading = std::move(*at);
        Under.erase(at);
        const Http::Response& answer = done.Answer;
        if (answer.Status != 200 && answer.Status != 404)
            goesOn = false;
        const bool forCard = loading.Out.empty();
        if (forCard)
            loading.Out.push_back(std::make_shared<Picture>());
        bool good = answer.Ok();
        if (!good)
            LogPrint("badges: no picture: HTTP %ld %s\n", answer.Status, answer.Error.c_str());
        for (const auto& out : loading.Out)
            if (good && !Decode(answer.Body, *out))
            {
                LogPrint("badges: %zu bytes that are no picture\n", answer.Body.size());
                good = false;
            }
        for (const auto& out : loading.Out)
            out->Failed = !out->Ready;
        if (!good || File.empty() || StoredBytes > kMaxStored)
            continue;
        std::string& png = Stored[NameOf(loading.Url)];
        StoredBytes += answer.Body.size() - png.size();
        png = std::move(done.Answer.Body);
        Changed = true;
        Fetched += forCard;
    }
    return goesOn;
}

void Badges::DropLoading()
{
    for (const Loading& loading : Under)
        for (const auto& out : loading.Out)
            out->Failed = true;
    Under.clear();
    if (Server)
        Server->Clear();
}

void Badges::ReadStored(const std::string& file)
{
    if (Changed)
        WriteStored();
    File = file;
    Stored.clear();
    StoredBytes = 0;
    if (file.empty())
        return;
    const u64 start = TimeUS();
    RecoverFile(file);
    std::string text;
    if (FILE* f = fopen(file.c_str(), "rb"))
    {
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size > 0 && (size_t)size < 2 * kMaxStored)
        {
            text.resize(size);
            if (fread(text.data(), size, 1, f) != 1)
                text.clear();
        }
        fclose(f);
    }
    if (text.compare(0, sizeof(kFileHead), kFileHead, sizeof(kFileHead)) != 0)
        return; // none yet, or not one of these
    for (size_t at = sizeof(kFileHead); at + 6 <= text.size();)
    {
        u16 name;
        u32 png;
        memcpy(&name, &text[at], 2);
        memcpy(&png, &text[at + 2], 4);
        at += 6;
        if (png > kMaxBytes || at + name + png > text.size())
            break;
        Stored[text.substr(at, name)] = text.substr(at + name, png);
        StoredBytes += png;
        at += name + png;
    }
    LogPrint("badges: %zu on the card, %zu KB, read in %.0f ms\n", Stored.size(), StoredBytes / 1024,
             (TimeUS() - start) / 1000.0);
}

void Badges::WriteStored()
{
    Changed = false; // also when it fails: they are asked for another time
    const u64 start = TimeUS();
    std::string text(kFileHead, sizeof(kFileHead));
    text.reserve(text.size() + StoredBytes + Stored.size() * 32);
    for (const auto& [name, png] : Stored)
    {
        const u16 nameLength = (u16)name.size();
        const u32 pngLength = (u32)png.size();
        text.append((const char*)&nameLength, 2);
        text.append((const char*)&pngLength, 4);
        text += name;
        text += png;
    }
    if (MakeDirs(File.substr(0, File.rfind('/'))) && ReplaceFile(File, text.data(), text.size()))
        LogPrint("badges: %zu kept on the card, %zu KB, in %.0f ms\n", Stored.size(), text.size() / 1024,
                 (TimeUS() - start) / 1000.0);
    else
        LogPrint("badges: they could not be written to the card\n");
}

bool Badges::Decode(const std::string& png, Picture& out)
{
    int width = 0, height = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(png.data()), (int)png.size(), &width,
                                            &height, &channels, 4);
    if (!pixels)
        return false;
    out.Width = width;
    out.Height = height;
    out.Pixels.assign(pixels, pixels + (size_t)width * height * 4);
    stbi_image_free(pixels);
    out.Ready = true;
    return true;
}

}

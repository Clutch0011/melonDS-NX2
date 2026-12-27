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

#include "Log.h"
#include "Network.h"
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
    if (kept.Image && (!kept.Image->Failed || TimeMS() - kept.AskedAtMS < kAgainMS))
        return kept.Image;
    kept = {picture, TimeMS()};
    if (!Running)
    {
        Cancel.Reset();
        Quit = false;
        const int core = BackgroundCore();
        Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
        if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&Worker)))
            threadClose(&Worker);
        if (R_FAILED(rc))
        {
            LogPrint("badges: cannot start the thread (0x%x)\n", rc);
            return picture;
        }
        RegisterThread("badges", Worker.handle, core);
        Running = true;
    }
    picture->Failed = false;
    mutexLock(&Lock);
    Queue.push_back({url, picture});
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
    return picture;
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
    Forget();
}

void Badges::ThreadEntry(void* arg)
{
    static_cast<Badges*>(arg)->Run();
}

void Badges::Run()
{
    std::unique_ptr<Http::Client> client; // while there is something to ask
    mutexLock(&Lock);
    while (!Quit)
    {
        if (Queue.empty())
        {
            if (!client)
                condvarWait(&Wake, &Lock);
            else if (R_FAILED(condvarWaitTimeout(&Wake, &Lock, kIdleNS)) && Queue.empty())
            {
                mutexUnlock(&Lock);
                client.reset();
                mutexLock(&Lock);
            }
            continue;
        }
        const Job job = std::move(Queue.front());
        Queue.pop_front();
        mutexUnlock(&Lock);
        if (!client)
            client = std::make_unique<Http::Client>();
        Load(*client, job);
        mutexLock(&Lock);
    }
    mutexUnlock(&Lock);
}

void Badges::Load(Http::Client& client, const Job& job)
{
    if (!Network::MayBeOnline())
    {
        job.Out->Failed = true;
        return;
    }
    Http::Request request;
    Http::Response response;
    request.Url = job.Url;
    request.MaxBytes = kMaxBytes;
    request.Cancel = &Cancel;
    if (!client.Perform(request, response))
        LogPrint("badges: no picture: HTTP %ld %s\n", response.Status, response.Error.c_str());
    else if (!Decode(response.Body, *job.Out))
        LogPrint("badges: %zu bytes that are no picture\n", response.Body.size());
    else
        LogPrint("badges: %dx%d, %zu bytes in %.0f ms\n", job.Out->Width, job.Out->Height, response.Body.size(),
                 response.TotalMS);
    job.Out->Failed = !job.Out->Ready;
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

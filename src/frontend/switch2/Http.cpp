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

#include "Http.h"

#include "Log.h"
#include "Network.h"

#include <algorithm>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <switch.h>

#include <curl/curl.h>

namespace Switch2
{

namespace Http
{

namespace
{

constexpr long kConnectTimeoutS = 15;
// A transfer slower than this for this long has stalled.
constexpr long kStallBytesPerS = 256;
constexpr long kStallS = 20;
// The ssl service is asked once per buffer: a larger one means fewer calls
// in a download.
constexpr long kBufferSize = 128 * 1024;

Mutex Lock;
int Users = 0;

bool AcquireCurl()
{
    mutexLock(&Lock);
    if (Users == 0)
    {
        if (R_FAILED(Network::AcquireSockets("HTTPS")))
        {
            mutexUnlock(&Lock);
            return false;
        }
        const CURLcode code = curl_global_init(CURL_GLOBAL_ALL); // the ssl service too
        if (code != CURLE_OK)
        {
            LogPrint("https: curl did not start: %s (%d)\n", curl_easy_strerror(code), (int)code);
            Network::ReleaseSockets("HTTPS");
            mutexUnlock(&Lock);
            return false;
        }
        LogPrint("https: started, %s\n", curl_version());
    }
    Users++;
    mutexUnlock(&Lock);
    return true;
}

void ReleaseCurl()
{
    mutexLock(&Lock);
    if (--Users == 0)
    {
        curl_global_cleanup();
        Network::ReleaseSockets("HTTPS");
    }
    mutexUnlock(&Lock);
}

struct Transfer
{
    const Request& Req;
    Response& Res;
    bool TooLarge = false;
    bool Refused = false; // by Request::Write
};

bool Cancelled(const Request& request)
{
    return request.Cancel && request.Cancel->Cancelled();
}

size_t OnBody(char* data, size_t size, size_t count, void* user)
{
    Transfer& t = *static_cast<Transfer*>(user);
    const size_t length = size * count;
    if (Cancelled(t.Req))
        return 0;
    if (t.Res.Bytes + length > t.Req.MaxBytes)
    {
        t.TooLarge = true;
        return 0;
    }
    t.Res.Bytes += length;
    if (!t.Req.Write)
        t.Res.Body.append(data, length);
    else if (!t.Req.Write(data, length))
    {
        t.Refused = true;
        return 0;
    }
    return length;
}

size_t OnHeader(char* data, size_t size, size_t count, void* user)
{
    Transfer& t = *static_cast<Transfer*>(user);
    const size_t length = size * count;
    std::string line(data, length);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.pop_back();
    if (line.compare(0, 5, "HTTP/") == 0)
        t.Res.Headers.clear(); // of a redirect before
    else if (const size_t colon = line.find(':'); colon != std::string::npos)
    {
        std::string name = line.substr(0, colon);
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)tolower(c); });
        const size_t start = line.find_first_not_of(" \t", colon + 1);
        t.Res.Headers.push_back({std::move(name), start == std::string::npos ? "" : line.substr(start)});
    }
    return length;
}

int OnProgress(void* user, curl_off_t total, curl_off_t done, curl_off_t, curl_off_t)
{
    const Request& request = static_cast<Transfer*>(user)->Req;
    if (request.Cancel)
        request.Cancel->SetLookup(0); // never called during one
    if (request.Progress)
        request.Progress(done > 0 ? (u64)done : 0, total > 0 ? (u64)total : 0);
    return Cancelled(request) ? 1 : 0;
}

int OnTrace(CURL*, curl_infotype type, char* data, size_t length, void* user)
{
    if (type != CURLINFO_TEXT) // never what was sent or received
        return 0;
    std::string text(data, length);
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
        text.pop_back();
    static_cast<Transfer*>(user)->Req.Trace(text.c_str());
    return 0;
}

// Before each lookup, on the request's thread, where the lookup itself runs
// too (this curl has no resolver thread). Not 0 ends the request.
int OnLookup(void*, void*, void* user)
{
    Canceller& cancel = *static_cast<Canceller*>(user);
    cancel.SetLookup(resolverGetCancelHandle()); // for the next lookup
    return cancel.Cancelled() ? 1 : 0;
}

// The options for a request. error: CURL_ERROR_SIZE. The headers, to be freed
// when the handle does not point at them any more.
curl_slist* SetUp(CURL* c, Transfer& transfer, char* error)
{
    const Request& request = transfer.Req;
    curl_easy_setopt(c, CURLOPT_URL, request.Url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, UserAgent().c_str());
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutS);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, kStallBytesPerS);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, kStallS);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, kBufferSize);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, ""); // all curl can unpack (gzip)
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, OnBody);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, OnHeader);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &transfer);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, OnProgress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &transfer);
    if (request.Cancel)
    {
        curl_easy_setopt(c, CURLOPT_RESOLVER_START_FUNCTION, OnLookup);
        curl_easy_setopt(c, CURLOPT_RESOLVER_START_DATA, request.Cancel);
    }
    if (request.Trace)
    {
        curl_easy_setopt(c, CURLOPT_VERBOSE, 1L);
        curl_easy_setopt(c, CURLOPT_DEBUGFUNCTION, OnTrace);
        curl_easy_setopt(c, CURLOPT_DEBUGDATA, &transfer);
    }
    if (request.IsPost)
    {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)request.PostData.size());
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, request.PostData.c_str());
    }
    curl_slist* headers = nullptr;
    for (const std::string& h : request.Headers)
        headers = curl_slist_append(headers, h.c_str());
    if (headers)
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    return headers;
}

// The response, once curl is done with the request.
void Finish(CURL* c, Transfer& transfer, CURLcode code, const char* error)
{
    const Request& request = transfer.Req;
    Response& response = transfer.Res;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &response.Status);
    curl_easy_getinfo(c, CURLINFO_REDIRECT_COUNT, &response.Redirects);
    auto time = [&](CURLINFO what) {
        curl_off_t us = 0;
        curl_easy_getinfo(c, what, &us);
        return us / 1000.0;
    };
    response.DnsMS = time(CURLINFO_NAMELOOKUP_TIME_T);
    response.ConnectMS = time(CURLINFO_CONNECT_TIME_T);
    response.TlsMS = time(CURLINFO_APPCONNECT_TIME_T);
    response.FirstByteMS = time(CURLINFO_STARTTRANSFER_TIME_T);
    response.TotalMS = time(CURLINFO_TOTAL_TIME_T);
    response.Curl = (int)code;
    if (code != CURLE_OK)
    {
        response.Status = 0; // an answer that was cut off is none
        if (Cancelled(request))
            response.Error = "Cancelled";
        else if (transfer.TooLarge)
            response.Error = "The answer is larger than expected";
        else if (transfer.Refused)
            response.Error = "The data could not be stored";
        else
            response.Error = error[0] ? error : curl_easy_strerror(code);
    }
}

}

const std::string& UserAgent()
{
    static const std::string text = []() {
        const u32 v = hosversionGet();
        char s[96];
        snprintf(s, sizeof(s), "melonDS-NX2/" MELONDS_NX2_VERSION " (Nintendo Switch 2 %u.%u.%u)",
                 (unsigned)HOSVER_MAJOR(v), (unsigned)HOSVER_MINOR(v), (unsigned)HOSVER_MICRO(v));
        return std::string(s);
    }();
    return text;
}

void Canceller::Cancel()
{
    Set = true;
    if (const u32 lookup = Lookup.exchange(0))
    {
        const Result rc = resolverCancel(lookup);
        LogPrint("https: a DNS lookup cancelled: rc 0x%x\n", rc);
    }
}

std::string Response::Header(const char* name) const
{
    for (const auto& [key, value] : Headers)
        if (key == name)
            return value;
    return "";
}

Client::Client()
{
    Started = AcquireCurl();
    if (Started)
        Handle = curl_easy_init();
}

Client::~Client()
{
    if (Handle)
        curl_easy_cleanup(Handle);
    if (Started)
        ReleaseCurl();
}

bool Client::Perform(const Request& request, Response& response)
{
    response = Response();
    if (!Handle)
    {
        response.Curl = CURLE_FAILED_INIT;
        response.Error = "The network did not start";
        return false;
    }

    Transfer transfer {request, response};
    char error[CURL_ERROR_SIZE] = {};
    curl_easy_reset(Handle); // the options only: the connection stays open
    curl_slist* headers = SetUp(Handle, transfer, error);
    Finish(Handle, transfer, curl_easy_perform(Handle), error);
    if (request.Cancel)
        request.Cancel->SetLookup(0);

    // Nothing in the handle may point at what goes away here.
    curl_easy_reset(Handle);
    curl_slist_free_all(headers);
    return response.Ok();
}

struct Group::One
{
    Request Req;
    Response Res;
    Transfer Of {Req, Res};
    char Error[CURL_ERROR_SIZE] = {};
    CURL* Handle = nullptr;
    curl_slist* Headers = nullptr;
};

Group::Group()
{
    Started = AcquireCurl();
    if (Started)
        Handle = curl_multi_init(); // keeps the connections
}

Group::~Group()
{
    Clear();
    if (Handle)
        curl_multi_cleanup(Handle);
    if (Started)
        ReleaseCurl();
}

void Group::Clear()
{
    for (const auto& one : Under)
    {
        if (!one->Handle)
            continue;
        curl_multi_remove_handle(Handle, one->Handle);
        curl_easy_cleanup(one->Handle);
        curl_slist_free_all(one->Headers);
    }
    Under.clear();
}

void Group::Start(Request request)
{
    auto one = std::make_unique<One>();
    one->Req = std::move(request);
    CURL* c = Handle ? curl_easy_init() : nullptr;
    if (c)
    {
        one->Headers = SetUp(c, one->Of, one->Error);
        if (curl_multi_add_handle(Handle, c) == CURLM_OK)
            one->Handle = c;
        else
        {
            curl_easy_cleanup(c);
            curl_slist_free_all(one->Headers);
        }
    }
    Under.push_back(std::move(one));
}

std::vector<Group::Done> Group::Step(int ms)
{
    std::vector<Done> done;
    auto end = [&](size_t at) {
        done.push_back({std::move(Under[at]->Req.Url), std::move(Under[at]->Res)});
        Under.erase(Under.begin() + at);
    };
    for (size_t i = Under.size(); i-- > 0;)
    {
        if (Under[i]->Handle)
            continue;
        Under[i]->Res.Curl = CURLE_FAILED_INIT;
        Under[i]->Res.Error = "The network did not start";
        end(i);
    }
    if (Under.empty())
        return done;

    // What has come, then a wait for more, then that.
    for (int turn = 0; turn < 2; turn++)
    {
        int running = 0, left = 0;
        const CURLMcode code = curl_multi_perform(Handle, &running);
        while (const CURLMsg* message = curl_multi_info_read(Handle, &left))
        {
            if (message->msg != CURLMSG_DONE)
                continue;
            CURL* c = message->easy_handle;
            const CURLcode result = message->data.result; // gone with the handle
            const auto at = std::find_if(Under.begin(), Under.end(), [&](const auto& o) { return o->Handle == c; });
            if (at == Under.end())
                continue;
            One& one = **at;
            Finish(c, one.Of, result, one.Error);
            curl_multi_remove_handle(Handle, c);
            curl_easy_cleanup(c);
            curl_slist_free_all(one.Headers);
            end(at - Under.begin());
        }
        if (code != CURLM_OK)
        {
            // Out of memory, or a mistake here: none of them goes on.
            for (const auto& one : Under)
            {
                one->Res.Curl = CURLE_FAILED_INIT;
                one->Res.Error = curl_multi_strerror(code);
                done.push_back({one->Req.Url, one->Res});
            }
            Clear();
        }
        if (turn || !done.empty() || Under.empty())
            break;
        curl_multi_poll(Handle, nullptr, 0, ms, nullptr);
    }
    return done;
}

}

}

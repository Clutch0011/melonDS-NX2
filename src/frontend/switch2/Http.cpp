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

// Before each lookup, on the request's thread, where the lookup itself runs
// too (this curl has no resolver thread). Not 0 ends the request.
int Client::OnLookup(void*, void*, void* user)
{
    Canceller& cancel = *static_cast<Canceller*>(user);
    cancel.SetLookup(resolverGetCancelHandle()); // for the next lookup
    return cancel.Cancelled() ? 1 : 0;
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
    CURL* c = Handle;
    curl_easy_reset(c); // the options only: the connection stays open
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

    const CURLcode code = curl_easy_perform(c);
    if (request.Cancel)
        request.Cancel->SetLookup(0);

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

    // Nothing in the handle may point at what goes away here.
    curl_easy_reset(c);
    curl_slist_free_all(headers);
    return response.Ok();
}

}

}

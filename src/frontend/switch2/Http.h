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

#ifndef SWITCH2_HTTP_H
#define SWITCH2_HTTP_H

#include <atomic>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <switch/types.h>

typedef void CURL;

namespace Switch2
{

// HTTPS for the parts of the app that go online by themselves (not the
// games: those have Network.h): curl from devkitPro's portlibs, whose TLS is
// the console's own ssl service with its built-in root certificates. The
// server's certificate is always checked, there is no way around it here.
namespace Http
{

// The name the app goes by, the same in every request: "melonDS-NX2/4.1
// (Nintendo Switch 2 20.0.0)". RetroAchievements tells its clients apart by
// it (product/numeric version, the system in parentheses).
const std::string& UserAgent();

// Ends a request from another thread, at once also during the DNS lookup,
// which curl itself cannot end (with no answer from the DNS server it takes
// many seconds).
class Canceller
{
public:
    void Cancel(); // any thread
    void Reset() { Set = false; }
    bool Cancelled() const { return Set; }

    // The request's thread: a lookup begins, with its handle, or is over (0).
    void SetLookup(u32 handle) { Lookup = handle; }

private:
    std::atomic<bool> Set {false};
    std::atomic<u32> Lookup {0}; // the one under way (resolverGetCancelHandle)
};

struct Request
{
    std::string Url; // https only, also after redirects
    // A POST with this body when IsPost (a form, unless Headers has another
    // Content-Type), otherwise a GET.
    bool IsPost = false;
    std::string PostData;
    std::vector<std::string> Headers; // "Name: value"

    // The body goes to Response::Body, or in pieces to Write where that is
    // set (false from it ends the transfer). More than MaxBytes fails.
    std::function<bool(const void* data, size_t length)> Write;
    u64 MaxBytes = 8 * 1024 * 1024;
    // Of the body so far; total is 0 while it is not known.
    std::function<void(u64 done, u64 total)> Progress;
    Canceller* Cancel = nullptr;

    // Where set, what curl and its TLS layer tell about the connection, for
    // the probe's log. No headers and no bodies.
    std::function<void(const char* text)> Trace;
};

struct Response
{
    // The HTTP status; 0 when there was no answer (then Error says why).
    long Status = 0;
    std::string Body;
    std::string Error;
    int Curl = 0; // CURLcode
    // Lower-case names. Of the last answer, after redirects.
    std::vector<std::pair<std::string, std::string>> Headers;
    std::string Header(const char* name) const;

    // Milliseconds since the start; those of a step that did not take place
    // (an open connection used again) are 0.
    double DnsMS = 0, ConnectMS = 0, TlsMS = 0, FirstByteMS = 0, TotalMS = 0;
    u64 Bytes = 0;
    long Redirects = 0;

    bool Ok() const { return Curl == 0 && Status >= 200 && Status < 300; }
};

// One connection, kept open between requests to the same server. Each
// Client is for one thread at a time; Perform blocks, so never the main
// thread. The sockets and curl start with the first Client and stop with the
// last one.
//
// PostData and Url can hold a login: neither is ever logged here.
class Client
{
public:
    Client();
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool Perform(const Request& request, Response& response); // Response::Ok()

private:
    static int OnLookup(void* resolver, void* reserved, void* user);

    CURL* Handle = nullptr;
    bool Started = false;
};

}

}

#endif

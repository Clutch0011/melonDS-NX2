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

#ifndef SWITCH2_ONLINEPROBE_H
#define SWITCH2_ONLINEPROBE_H

#include <atomic>
#include <string>

#include <switch.h>

namespace Switch2
{

namespace Http
{
class Client;
}

// Step 0 of the online features (release notes, updates, achievements):
// measurements only. With "debug.online_probe = 1" in config.ini the app
// looks, once per start, at what they would stand on and logs "online:"
// lines:
//  1. the connection, the ssl service and its root certificates for the
//     servers we need,
//  2. requests to those servers: GitHub's list of releases, a question to
//     RetroAchievements without an account and one of its badges, then the
//     same connection used again,
//  3. servers with a bad certificate, which must be refused,
//  4. the download of a release file to the SD card, with its SHA-256,
//  5. the app's own .nro moved aside and back while it runs,
//  6. the system's keyboard (on the main thread; only the length of what is
//     typed is logged),
//  7. the app started again through the homebrew loader.
// 1-5 run on a thread, 6 and 7 are the main loop's, when the thread is done.
class OnlineProbe
{
public:
    // The argument the app starts itself with in 7: that run only logs that
    // it came, and does not probe again.
    static constexpr const char* kRestartArgument = "--online-probe-restarted";

    ~OnlineProbe() { Stop(); }

    // nroPath: argv[0], may be empty.
    bool Start(const std::string& nroPath);
    void Stop();

    // A note for the screen when the probe moves on (main thread only).
    bool TakeNotice(std::string& text);

    // Whether the thread is done and the main thread's part is due; true
    // once. Outside of a game only.
    bool TakeMainPart();
    // 6. Blocks while the keyboard is up.
    void Keyboard();
    // 7. Whether the loader starts the app again when it ends now.
    bool PrepareRestart();

private:
    static void ThreadEntry(void* arg);
    void Run();

    void Certificates();
    void Requests(Http::Client& client);
    void BadCertificates(Http::Client& client);
    void Download(Http::Client& client);
    void MoveNro();

    Thread Worker = {};
    bool Running = false;
    std::atomic<bool> Quit {false};
    std::atomic<int> Notice {0};
    std::atomic<bool> Done {false};
    bool MainPartTaken = false;
    std::string NroPath;
};

}

#endif

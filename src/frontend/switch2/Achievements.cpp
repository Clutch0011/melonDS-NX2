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

#include "Achievements.h"

#include "Lang.h"
#include "Log.h"
#include "NDS.h"
#include "Network.h"
#include "RomHash.h"
#include "SafeFile.h"
#include "Util.h"

#include <algorithm>
#include <ctype.h>
#include <iterator>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "rc_api_runtime.h"
#include "rc_api_user.h"
#include "rc_client.h"
#include "rc_consoles.h"
#include "rc_hash.h"

namespace Switch2
{

namespace
{

constexpr const char* kAccountName = "retroachievements.txt";
constexpr const char* kAccountHead = "melonDS NX2 RetroAchievements 1";
constexpr const char* kUnsentName = "retroachievements-unsent.txt";
constexpr const char* kUnsentHead = "melonDS NX2 RetroAchievements unsent 1";
constexpr const char* kSessionHead = "melonDS NX2 RetroAchievements unlocks 1";
constexpr const char* kCardFolder = "achievements";

constexpr size_t kStackSize = 0x40000; // curl
constexpr int kPriority = 0x3B;        // as the save writer: below every emulation thread
// The connection closes after this long without a request: longer than the
// two minutes between rcheevos's pings.
constexpr u64 kIdleNS = 150'000'000'000;
constexpr u64 kExitWaitMS = 5000; // for an unlock under way
constexpr u64 kRetryMS[] = {10000, 20000, 40000, 80000, 120000};
constexpr u64 kReportMS = 60000;
constexpr u64 kUnclearMS = 30 * 60000; // Verdict::Unclear
// The server takes "so long ago" up to here, and what is longer for a mistake:
// it then counts from now.
constexpr u64 kLongestAgoS = 14 * 24 * 60 * 60;

// How long the progress of a state waits for the game's achievements
// (OnStateLoaded): half a minute of the game.
constexpr u32 kWaitFrames = 30 * 60;

// From here on they are no achievements but notes of the server's, such as
// "Warning: Unknown Emulator" (RC_CLIENT_ACHIEVEMENT_WARNING_ID).
constexpr u32 kServerNoteID = 101000001;
// A game's number is above this when the server knows the ROM, but as a
// version of the game that its achievements are not for (another region's,
// say): such a game has the notes above and no achievements.
constexpr u32 kOtherVersionID = 1'000'000'000;

constexpr u32 kMainRAMSize = 0x400000; // of a DS
constexpr u32 kDTCMAddress = 0x1000000; // where rcheevos has it (consoleinfo.c)

Achievements* Self(const rc_client_t* client)
{
    return static_cast<Achievements*>(rc_client_get_userdata(client));
}

void Wipe(std::string& text)
{
    volatile char* p = text.data();
    for (size_t i = 0; i < text.size(); i++)
        p[i] = 0;
    text.clear();
}

// The value of a one-letter parameter in "r=login2&u=...", or empty.
std::string Param(const char* text, char name)
{
    for (const char* p = text; p && *p; p++)
    {
        if (p[0] != name || p[1] != '=' || (p != text && p[-1] != '&' && p[-1] != '?'))
            continue;
        const size_t length = strcspn(p + 2, "&");
        return std::string(p + 2, std::min<size_t>(length, 32));
    }
    return "";
}

// For a JSON text, between its quotes.
std::string Escaped(const std::string& text)
{
    std::string out;
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
            out += '\\';
        if ((unsigned char)c >= 0x20)
            out += c;
    }
    return out;
}

bool ReadWhole(const std::string& path, std::string& text)
{
    text.clear();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    bool ok = size >= 0;
    if (size > 0)
    {
        text.resize(size);
        ok = fread(text.data(), size, 1, f) == 1;
    }
    fclose(f);
    return ok;
}

// The server's name for the request.
std::string RequestName(const char* url, const char* post)
{
    std::string name = Param(post, 'r');
    if (name.empty())
        name = Param(url ? strchr(url, '?') : nullptr, 'r');
    return name.empty() ? "?" : name;
}

// As the server compares them.
bool SameUser(const std::string& a, const std::string& b)
{
    return strcasecmp(a.c_str(), b.c_str()) == 0;
}

// The server is there again after a while: those rcheevos tries again after
// (rc_client_should_retry).
bool GoesAway(int status)
{
    return status <= 0 || status == 429 || (status >= 502 && status <= 504) || (status >= 521 && status <= 525);
}

// The server does not take the kept login any more (another password, or
// logged out everywhere on the site).
bool LoginRefused(int result)
{
    return result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED;
}

}

Achievements::Achievements()
{
    mutexInit(&Lock);
    condvarInit(&Wake);
    ReadAccount();
    ReadUnsent();
}

// ------------------------------------------------------------------ Account

void Achievements::ReadAccount()
{
    const std::string path = DataPath(kAccountName);
    RecoverFile(path);
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return;
    char line[256];
    bool known = false;
    std::string shown;
    for (int i = 0; fgets(line, sizeof(line), f); i++)
    {
        line[strcspn(line, "\r\n")] = 0;
        if (i == 0)
            known = strcmp(line, kAccountHead) == 0;
        else if (strncmp(line, "user=", 5) == 0)
            UserName = line + 5;
        else if (strncmp(line, "name=", 5) == 0)
            shown = line + 5;
        else if (strncmp(line, "token=", 6) == 0)
            Token = line + 6;
    }
    fclose(f);
    memset(line, 0, sizeof(line));
    if (!known || UserName.empty())
    {
        LogPrint("achievements: %s cannot be used\n", kAccountName);
        UserName.clear();
        Wipe(Token);
        return;
    }
    User.Name = shown.empty() ? UserName : shown;
    User.Now = Token.empty() ? Account::State::LoggedOut : Account::State::LoggedIn;
    LogPrint("achievements: a login is kept: %s\n", Token.empty() ? "no" : "yes");
}

void Achievements::WriteAccount()
{
    const std::string path = DataPath(kAccountName);
    std::string text = std::string(kAccountHead) + "\nuser=" + UserName + "\nname=" + User.Name + "\ntoken=" + Token + "\n";
    if (!ReplaceFile(path, text.data(), text.size()))
        LogPrint("achievements: %s could not be written\n", kAccountName);
    Wipe(text);
}

void Achievements::LogIn(const std::string& name, const std::string& password)
{
    Settle();
    if (User.Now == Account::State::LoggingIn || !EnsureClient())
        return;
    rc_client_logout(Client);
    GameReady = false;
    RetryAtMS = 0;
    Retries = 0;
    BeginAfterKept = false;
    LoginCount++;
    NoneLive();
    User.Now = Account::State::LoggingIn;
    User.Name = name;
    User.Problem.clear();
    LogPrint("achievements: logging in\n");
    rc_client_begin_login_with_password(Client, name.c_str(), password.c_str(), OnLogin, this);
}

void Achievements::OnLogin(int result, const char* error, rc_client_t* client, void* self)
{
    Achievements& a = *static_cast<Achievements*>(self);
    if (a.Stopping)
        return;
    const rc_client_user_t* user = result == RC_OK ? rc_client_get_user_info(client) : nullptr;
    if (!user)
    {
        LogPrint("achievements: login failed (%d)\n", result);
        a.User.Now = Account::State::LoggedOut;
        a.UserName = a.User.Name;
        a.UnsentChanged();
        Wipe(a.Token);
        if (result == RC_INVALID_CREDENTIALS)
            a.User.Problem = T("The user name or the password is wrong.");
        else if (result == RC_NO_RESPONSE)
            a.User.Problem = T("No connection to RetroAchievements.");
        else
            a.User.Problem = std::string("RetroAchievements: ") + (error ? error : rc_error_str(result));
        return;
    }
    a.User.Now = Account::State::LoggedIn;
    a.User.Name = user->display_name;
    a.User.Problem.clear();
    a.UserName = user->username;
    a.Token = user->token;
    a.WriteAccount();
    a.KeptAtMS = 0; // now
    a.UnsentChanged();
    LogPrint("achievements: logged in\n");
    a.Begin(); // for a game that is running
}

void Achievements::LogOut()
{
    LogPrint("achievements: logged out\n");
    Settle();
    if (Client)
        rc_client_logout(Client);
    GameReady = false;
    HideIndicators();
    RetryAtMS = 0;
    Retries = 0;
    BeginAfterKept = false;
    KeptSent = 0;
    LoginCount++;
    NoneLive(); // they stay for the next login
    Wipe(Token);
    User.Now = Account::State::LoggedOut;
    User.Problem.clear();
    WriteAccount(); // the name only
}

void Achievements::EndLogin()
{
    LoginCount++;
    Wipe(Token);
    User.Now = Account::State::LoggedOut;
    User.Problem = T("The login is no longer valid. Log in again.");
    WriteAccount();
    Say(T("RetroAchievements: log in again in Settings"));
}

// ---------------------------------------------- Unlocked, and not sent yet

void Achievements::ReadUnsent()
{
    const std::string path = DataPath(kUnsentName);
    RecoverFile(path);
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return;
    char line[256];
    bool known = false;
    for (int i = 0; fgets(line, sizeof(line), f); i++)
    {
        line[strcspn(line, "\r\n")] = 0;
        if (i == 0)
        {
            known = strcmp(line, kUnsentHead) == 0;
            if (!known)
                break;
            continue;
        }
        // The achievement, the time, the ROM, the user.
        Kept kept;
        unsigned long long at = 0;
        char hash[33] = {};
        int user = 0;
        if (sscanf(line, "%u %llu %32[0-9a-f] %n", &kept.ID, &at, hash, &user) != 3 || user == 0 || !line[user] ||
            kept.ID == 0 || kept.ID >= kServerNoteID || FindUnsent(kept.ID, line + user))
            continue;
        kept.At = at;
        kept.Hash = hash;
        kept.User = line + user;
        Unsent.push_back(std::move(kept));
    }
    fclose(f);
    if (!known)
        LogPrint("achievements: %s cannot be used\n", kUnsentName);
    UnsentText = CountUnsent();
    if (!Unsent.empty())
        LogPrint("achievements: %zu unlocked before and not sent yet\n", Unsent.size());
}

std::string Achievements::CountUnsent()
{
    User.Unsent = 0;
    std::string text = std::string(kUnsentHead) + "\n";
    for (const Kept& kept : Unsent)
    {
        User.Unsent += SameUser(kept.User, UserName);
        char line[96];
        snprintf(line, sizeof(line), "%u %llu %s ", kept.ID, (unsigned long long)kept.At, kept.Hash.c_str());
        text += line + kept.User + "\n";
    }
    return Unsent.empty() ? "" : text;
}

void Achievements::UnsentChanged()
{
    const std::string text = CountUnsent();
    mutexLock(&Lock);
    const bool changed = text != UnsentText;
    UnsentText = text;
    UnsentDue |= changed;
    mutexUnlock(&Lock);
    if (!changed)
        return;
    // The card is slow for the main thread, which has a frame to make.
    if (StartWorker())
    {
        mutexLock(&Lock);
        condvarWakeOne(&Wake);
        mutexUnlock(&Lock);
    }
    else
    {
        UnsentDue = false;
        WriteUnsent(text);
    }
}

void Achievements::WriteUnsent(const std::string& text)
{
    const std::string path = DataPath(kUnsentName);
    if (text.empty())
        remove(path.c_str());
    else if (!ReplaceFile(path, text.data(), text.size()))
        LogPrint("achievements: %s could not be written\n", kUnsentName);
}

Achievements::Kept* Achievements::FindUnsent(u32 id, const std::string& user)
{
    for (Kept& kept : Unsent)
        if (kept.ID == id && SameUser(kept.User, user))
            return &kept;
    return nullptr;
}

bool Achievements::KeepUnlock(const Call& call, const char* post)
{
    if (Kept* kept = FindUnsent(call.Unlock, call.User))
    {
        kept->Live = true;
        return true;
    }
    // rcheevos tries one again ("o": so many seconds ago) that is not there any
    // more: SendKept was faster, or it is of the account before, whose unlock
    // rcheevos would now send for this one.
    if (!Param(post, 'o').empty())
        return false;
    Kept kept;
    kept.ID = call.Unlock;
    kept.Hash = Param(post, 'm');
    kept.User = call.User;
    kept.At = UTCNow();
    kept.Live = true;
    const u64 at = kept.At;
    Unsent.push_back(std::move(kept));
    UnsentChanged();
    AddToSession(call.Unlock, at); // after it: this file must never say more than the server and that one do
    return true;
}

bool Achievements::SendKept()
{
    if (KeptUnderWay)
        return true;
    if (!Enabled || Ending || Token.empty() || User.Now != Account::State::LoggedIn)
        return false;
    const u64 now = TimeMS();
    for (Kept& kept : Unsent)
    {
        // Before a game begins, also those rcheevos is waiting to try again: the
        // server then knows them when it tells what is unlocked.
        if (!SameUser(kept.User, UserName) || now < kept.NotBeforeMS || (kept.Live && !BeginAfterKept))
            continue;
        rc_api_award_achievement_request_t unlock = {};
        unlock.username = UserName.c_str();
        unlock.api_token = Token.c_str();
        unlock.achievement_id = kept.ID;
        unlock.game_hash = kept.Hash.c_str();
        if (const u64 utc = UTCNow(); kept.At && utc > kept.At)
            unlock.seconds_since_unlock = (u32)std::min(utc - kept.At, kLongestAgoS);
        rc_api_request_t request = {};
        const bool made = rc_api_init_award_achievement_request(&request, &unlock) == RC_OK;
        if (made)
        {
            LogPrint("achievements: sending %u, unlocked %u s ago\n", kept.ID, unlock.seconds_since_unlock);
            auto call = std::make_unique<Call>();
            call->Name = "awardachievement";
            call->Url = request.url;
            call->Post = request.post_data;
            call->ContentType = request.content_type;
            call->Unlock = kept.ID;
            call->User = UserName;
            call->Login = LoginCount;
            KeptUnderWay = true;
            Ask(std::move(call));
        }
        else
            kept.NotBeforeMS = now + kUnclearMS;
        rc_api_destroy_request(&request);
        if (made)
            return true;
    }
    return false;
}

void Achievements::AfterKept(Verdict verdict)
{
    KeptUnderWay = false;
    if (Stopping)
        return;
    if (verdict == Verdict::NoAnswer)
    {
        const u64 wait = kRetryMS[std::min<size_t>(KeptRetries, std::size(kRetryMS) - 1)];
        KeptRetries++;
        KeptAtMS = TimeMS() + wait;
        LogPrint("achievements: %u not sent yet; trying again in %llu s\n", User.Unsent, (unsigned long long)wait / 1000);
    }
    else
    {
        KeptRetries = 0;
        if (verdict == Verdict::Sent)
            KeptSent++;
        else if (verdict == Verdict::Refused)
            Say(T("RetroAchievements did not accept an achievement"));
        if (SendKept())
            return;
    }
    UnsentChanged();
    TellKept();
    if (BeginAfterKept)
    {
        BeginAfterKept = false;
        NoAnswerYet = verdict == Verdict::NoAnswer;
        BeginGame();
    }
}

void Achievements::TellKept()
{
    if (!KeptSent || !Console)
        return; // told when a game starts
    Say(TF("Kept achievements sent: %u", KeptSent));
    KeptSent = 0;
}

Achievements::Verdict Achievements::TakeAnswer(const Call& call, const rc_api_server_response_t& response)
{
    const int status = response.http_status_code;
    rc_api_award_achievement_response_t answer;
    const int result = rc_api_process_award_achievement_server_response(&answer, &response);
    const bool accepted = result == RC_OK && answer.response.succeeded;
    rc_api_destroy_award_achievement_response(&answer);

    Verdict verdict;
    if (accepted)
        verdict = Verdict::Sent;
    else if (GoesAway(status))
        verdict = Verdict::NoAnswer;
    else if (status == 401)
        verdict = Verdict::LoggedOut;
    else if (call.Body[0] == '{' && status >= 200 && status < 500 && status != 403 && status != 408)
        verdict = Verdict::Refused; // a 403 may be about this app, and a later version of it be welcome
    else
        verdict = Verdict::Unclear;

    if (Kept* kept = FindUnsent(call.Unlock, call.User))
    {
        if (verdict == Verdict::Sent || verdict == Verdict::Refused)
        {
            Unsent.erase(Unsent.begin() + (kept - Unsent.data()));
            if (call.Callback)
                UnsentChanged();
            else
                CountUnsent(); // the file once, after the last one (AfterKept)
        }
        else if (call.Callback && verdict != Verdict::NoAnswer)
            kept->Live = false; // rcheevos gives up
        if (verdict == Verdict::Unclear)
            kept->NotBeforeMS = TimeMS() + kUnclearMS;
    }
    if (verdict == Verdict::Sent)
        KeptAtMS = 0; // there is a connection: the others at once
    return verdict;
}

// --------------------------------------------------- A game without a connection

std::string Achievements::SetPath(const std::string& hash)
{
    return DataPath(kCardFolder) + "/" + hash + ".json";
}

std::string Achievements::SessionPath(const std::string& hash, const std::string& user)
{
    // One file for each account. Not with its name, which would get into the
    // log when a file cannot be written.
    u32 number = 2166136261u;
    for (const char c : user)
        number = (number ^ (u8)tolower((unsigned char)c)) * 16777619u;
    char name[16];
    snprintf(name, sizeof(name), "-%08x.txt", number);
    return DataPath(kCardFolder) + "/" + hash + name;
}

std::string Achievements::PicturesPath(const std::string& hash)
{
    return DataPath(kCardFolder) + "/" + hash + ".badges";
}

// The three requests a game starts with. What the thread needs to answer them
// from the card goes along: it does not look at anything else of this class.
void Achievements::PrepareCard(Call& call, const char* post)
{
    if (call.Name == "login2" && Param(post, 'p').empty())
    {
        call.On = Call::Card::Login;
        call.CardText = "{\"Success\":true,\"User\":\"" + Escaped(UserName) + "\",\"Token\":\"" + Escaped(Token) + "\"}";
    }
    else if (call.Name == "achievementsets")
        call.On = Call::Card::Set;
    else if (call.Name == "startsession")
    {
        call.On = Call::Card::Session;
        for (const Kept& kept : Unsent)
            if (SameUser(kept.User, UserName) && std::find(Hashes.begin(), Hashes.end(), kept.Hash) != Hashes.end())
                call.CardText += std::to_string(kept.ID) + " " + std::to_string(kept.At) + " 0\n";
    }
    else
        return;
    call.User = UserName;
    call.Hash = Param(post, 'm');
    call.Hashes = Hashes;
    call.CardFirst = CardOnly;
}

bool Achievements::AnswerFromCard(Call& call)
{
    // Both files of a game, or it is as if there were none: without the second
    // one, what is unlocked already would be unlocked again.
    auto known = [&](const std::string& hash) {
        const std::string set = SetPath(hash), session = SessionPath(hash, call.User);
        RecoverFile(set);
        RecoverFile(session);
        return FileExists(set) && FileExists(session);
    };
    const u64 start = TimeUS();
    std::string body;
    int status = 200;
    switch (call.On)
    {
    case Call::Card::Nothing:
        return false;
    case Call::Card::Login:
        if (std::none_of(call.Hashes.begin(), call.Hashes.end(), known))
            return false;
        body = std::move(call.CardText);
        break;
    case Call::Card::Set:
        if (!known(call.Hash))
        {
            if (std::none_of(call.Hashes.begin(), call.Hashes.end(), known))
                return false;
            // The game has another one, by which the server knew it.
            status = 404;
            body = "{\"Success\":false,\"Error\":\"Unknown game\",\"Code\":\"not_found\",\"Status\":404}";
        }
        else if (!ReadWhole(SetPath(call.Hash), body))
            return false;
        break;
    case Call::Card::Session:
    {
        std::string text;
        if (!known(call.Hash) || !ReadWhole(SessionPath(call.Hash, call.User), text) ||
            text.compare(0, strlen(kSessionHead), kSessionHead) != 0)
            return false;
        text += call.CardText;
        std::string unlocks[2];
        ReadUnlocks(text, [&](u32 id, u64 when, bool hardcore) {
            std::string& list = unlocks[hardcore];
            list += std::string(list.empty() ? "" : ",") + "{\"ID\":" + std::to_string(id) + ",\"When\":" +
                    std::to_string(when) + "}";
        });
        body = "{\"Success\":true,\"Unlocks\":[" + unlocks[0] + "],\"HardcoreUnlocks\":[" + unlocks[1] + "]}";
        break;
    }
    }
    call.Body = std::move(body);
    call.Status = status;
    call.FromCard = true;
    call.MS = (TimeUS() - start) / 1000.0;
    return true;
}

// After the first line, each has the achievement, the time, and 1 for one of
// the hardcore mode.
void Achievements::ReadUnlocks(const std::string& text, const std::function<void(u32, u64, bool)>& each)
{
    for (const char* line = strchr(text.c_str(), '\n'); line; line = strchr(line + 1, '\n'))
    {
        char *p, *q, *end;
        const unsigned long id = strtoul(line + 1, &p, 10);
        const unsigned long long when = std::min(strtoull(p, &q, 10), 0xFFFFFFFFFFull); // of a damaged file
        const long hardcore = strtol(q, &end, 10);
        if (id && p != q && q != end)
            each((u32)id, when, hardcore != 0);
    }
}

void Achievements::KeepSession(const Call& call)
{
    rc_api_server_response_t response = {};
    response.body = call.Body.c_str();
    response.body_length = call.Body.size();
    response.http_status_code = call.Status;
    rc_api_start_session_response_t session;
    if (rc_api_process_start_session_server_response(&session, &response) == RC_OK && session.response.succeeded)
    {
        std::string text = std::string(kSessionHead) + "\n";
        auto add = [&](const rc_api_unlock_entry_t* list, u32 count, const char* mode) {
            for (u32 i = 0; i < count; i++)
                text += std::to_string(list[i].achievement_id) + " " +
                        std::to_string((unsigned long long)std::max<time_t>(list[i].when, 0)) + mode;
        };
        add(session.unlocks, session.num_unlocks, " 0\n");
        add(session.hardcore_unlocks, session.num_hardcore_unlocks, " 1\n");
        Write(SessionPath(call.Hash, call.User), text);
        // It may be of the game before.
        if (Console && HashIndex < Hashes.size() && Hashes[HashIndex] == call.Hash)
            SessionText = std::move(text);
    }
    rc_api_destroy_start_session_response(&session);
}

void Achievements::AddToSession(u32 id, u64 at)
{
    if (SessionText.empty() || HashIndex >= Hashes.size())
        return;
    SessionText += std::to_string(id) + " " + std::to_string(at) + " 0\n";
    Write(SessionPath(Hashes[HashIndex], UserName), SessionText);
}

void Achievements::Write(const std::string& path, std::string text)
{
    const bool runs = StartWorker();
    if (!runs)
    {
        WriteCard(path, text);
        return;
    }
    mutexLock(&Lock);
    Writes[path] = std::move(text);
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
}

void Achievements::WriteCard(const std::string& path, const std::string& text)
{
    if (text.empty())
    {
        remove(path.c_str());
        return;
    }
    // A set is up to 1 MB and mostly the same as last time.
    std::string there;
    RecoverFile(path);
    if (ReadWhole(path, there) && there == text)
        return;
    const u64 start = TimeUS();
    const bool ok = MakeDirs(DataPath(kCardFolder)) && ReplaceFile(path, text.data(), text.size());
    if (ok)
        LogPrint("achievements: %zu bytes kept for a start without a connection, in %.0f ms\n", text.size(),
                 (TimeUS() - start) / 1000.0);
    else
        LogPrint("achievements: %s could not be written\n", FileNameOf(path).c_str());
}

// --------------------------------------------------------------------- Game

void Achievements::SetEnabled(bool on)
{
    if (on == Enabled)
        return;
    Settle();
    Enabled = on;
    LogPrint("achievements: %s\n", on ? "on" : "off");
    if (on)
    {
        KeptAtMS = 0; // now
        Begin();
    }
    else
    {
        RetryAtMS = 0;
        Retries = 0;
        BeginAfterKept = false;
        GameReady = false;
        if (Client)
            rc_client_unload_game(Client);
        HideIndicators();
    }
}

void Achievements::StartGame(melonDS::NDS* nds, const std::vector<std::string>& hashes)
{
    LookAt("");
    StopGame();
    Console = nds;
    Hashes = hashes;
    TellKept();
    Begin();
}

void Achievements::StopGame()
{
    Settle();
    if (!Console)
        return;
    LogFrameTimes();
    Console = nullptr;
    Hashes.clear();
    GameReady = PicturesDue = TryNextHash = NotKnown = BeginAfterKept = NoAnswerYet = false;
    SetText.clear();
    SessionText.clear();
    Waiting.clear();
    RetryAtMS = 0;
    Retries = 0;
    Messages.clear();
    // What is on its way to the server still goes there.
    if (Client)
        rc_client_unload_game(Client);
    HideIndicators();
    Pictures.Forget();
}

bool Achievements::EnsureClient()
{
    if (Client)
        return true;
    Client = rc_client_create(ReadMemory, OnServerCall);
    if (!Client)
        return false;
    rc_client_set_userdata(Client, this);
    rc_client_set_event_handler(Client, OnEvent);
    rc_client_set_get_time_millisecs_function(Client, [](const rc_client_t*) -> rc_clock_t { return TimeMS(); });
    rc_client_enable_logging(Client, RC_CLIENT_LOG_LEVEL_WARN, OnLogMessage);
    rc_client_set_hardcore_enabled(Client, 0);
    rc_client_set_unofficial_enabled(Client, 0);
    rc_client_set_encore_mode_enabled(Client, 0);
    return true;
}

void Achievements::Begin()
{
    RetryAtMS = 0;
    TryNextHash = NotKnown = false;
    if (!Enabled || Ending || !Console || Hashes.empty() || Token.empty() || User.Now != Account::State::LoggedIn)
        return;
    BeginAfterKept = true;
    if (SendKept())
        return; // AfterKept goes on
    BeginAfterKept = false;
    BeginGame();
}

void Achievements::BeginGame()
{
    if (!Enabled || Ending || !Console || Hashes.empty() || Token.empty() ||
        User.Now != Account::State::LoggedIn || !EnsureClient())
        return;
    CardOnly = NoAnswerYet;
    NoAnswerYet = false;
    SetText.clear();
    if (!rc_client_get_user_info(Client) && !TokenLogin)
    {
        TokenLogin = true;
        rc_client_begin_login_with_token(Client, UserName.c_str(), Token.c_str(), OnTokenLogin, this);
    }
    // rcheevos waits with it until the login is done.
    HashIndex = 0;
    rc_client_begin_load_game(Client, Hashes[0].c_str(), OnGameLoaded, this);
}

void Achievements::RetryLater()
{
    if (!Console || Stopping)
        return;
    if (Retries == 0)
        Say(T("No connection to RetroAchievements; trying again"));
    const u64 wait = kRetryMS[std::min<size_t>(Retries, std::size(kRetryMS) - 1)];
    Retries++;
    RetryAtMS = TimeMS() + wait;
    LogPrint("achievements: trying again in %llu s\n", (unsigned long long)wait / 1000);
}

void Achievements::OnTokenLogin(int result, const char* error, rc_client_t* client, void* self)
{
    Achievements& a = *static_cast<Achievements*>(self);
    a.TokenLogin = false;
    if (a.Stopping)
        return;
    if (result == RC_OK)
    {
        LogPrint("achievements: %s\n", a.CardOnly ? "no connection: from what is on the card" : "logged in with the kept login");
        const rc_client_user_t* user = a.CardOnly ? nullptr : rc_client_get_user_info(client);
        if (user && user->display_name && a.User.Name != user->display_name)
        {
            a.User.Name = user->display_name;
            a.WriteAccount();
        }
        return;
    }
    LogPrint("achievements: the kept login did not work (%d)\n", result);
    if (LoginRefused(result))
        a.EndLogin();
    else if (result != RC_ABORTED)
        a.RetryLater();
}

void Achievements::OnGameLoaded(int result, const char* error, rc_client_t* client, void* self)
{
    Achievements& a = *static_cast<Achievements*>(self);
    if (a.Stopping || !a.Console)
        return;
    switch (result)
    {
    case RC_OK:
        break;
    case RC_NO_GAME_LOADED:
        LogPrint("achievements: hash %s is not registered\n", a.Hashes[a.HashIndex].c_str());
        if (a.HashIndex + 1 < a.Hashes.size())
            a.TryNextHash = true; // not from in here
        else
        {
            a.NotKnown = true;
            a.Say(T("RetroAchievements does not know this ROM"));
        }
        return;
    case RC_LOGIN_REQUIRED: // OnTokenLogin has seen to it
    case RC_ABORTED:
        return;
    default:
        LogPrint("achievements: the game's achievements did not come (%d): %s\n", result, error ? error : "");
        if (a.AnswerStatus == 401)
            return; // Deliver ends the login
        if (a.CardOnly) // what is there is of no use
            a.Write(SetPath(a.Hashes[a.HashIndex]), "");
        a.RetryLater();
        return;
    }
    // Only the answer to this hash is this game's set. Another one may be
    // left: of the game before, whose answer came late, or of a hash of this
    // game that the server did not know, when this set came from the card.
    if (!a.SetText.empty() && a.SetHash == a.Hashes[a.HashIndex])
        a.Write(SetPath(a.Hashes[a.HashIndex]), std::move(a.SetText));
    a.SetText.clear();

    a.GameReady = a.PicturesDue = true;
    a.Retries = 0;
    a.Frames = 0;
    a.Reads = 0;
    a.FrameTicks = a.FrameTicksMax = 0;
    a.FramesAt = TimeMS();
    const rc_client_game_t* game = rc_client_get_game_info(client);
    rc_client_user_game_summary_t summary = {};
    rc_client_get_user_game_summary(client, &summary);
    LogPrint("achievements: game %u \"%s\" (hash %zu of %zu%s): %u of %u unlocked, %u not supported\n", game->id,
             game->title, a.HashIndex + 1, a.Hashes.size(), a.CardOnly ? ", from the card" : "",
             summary.num_unlocked_achievements, summary.num_core_achievements, summary.num_unsupported_achievements);
    if (summary.num_core_achievements)
        a.Say(TF("%s: %u of %u achievements", game->title, summary.num_unlocked_achievements,
                 summary.num_core_achievements));
    else if (game->id > kOtherVersionID)
        a.Say(T("RetroAchievements does not support this version of the game"));
    else
        a.Say(TF("%s has no achievements yet", game->title));
    if (a.CardOnly && summary.num_core_achievements)
        a.Say(T("No connection: what you unlock is sent later"));
}

void Achievements::Frame()
{
    if (!GameReady)
    {
        // Counts that are too old do not go with what the memory holds now.
        if (!Waiting.empty() && ++WaitedFrames > kWaitFrames)
        {
            LogPrint("achievements: the progress of the state is not used: the game's did not come in time\n");
            Waiting.clear();
        }
        return;
    }
    if (!Waiting.empty())
    {
        const std::vector<u8> progress = std::move(Waiting);
        LogPrint("achievements: %u frames after the state\n", WaitedFrames);
        OnStateLoaded(progress.data(), (u32)progress.size());
    }
    const u64 start = armGetSystemTick();
    rc_client_do_frame(Client);
    const u64 ticks = armGetSystemTick() - start;
    FrameTicks += ticks;
    FrameTicksMax = std::max(FrameTicksMax, ticks);
    Frames++;
}

void Achievements::LogFrameTimes()
{
    if (Frames)
        LogPrint("achievements: %u frames, %.1f us each, %.1f us at most, %llu reads each; %u came further, %u under "
                 "way\n",
                 Frames, armTicksToNs(FrameTicks) / 1000.0 / Frames, armTicksToNs(FrameTicksMax) / 1000.0,
                 (unsigned long long)(Reads / Frames), Moves, Starts);
    Frames = 0;
    Reads = 0;
    Moves = Starts = 0;
    FrameTicks = FrameTicksMax = 0;
    FramesAt = TimeMS();
}

void Achievements::OnReset()
{
    Waiting.clear();
    if (GameReady)
        rc_client_reset(Client);
    HideIndicators();
}

std::vector<u8> Achievements::SaveProgress()
{
    std::vector<u8> progress;
    if (!GameReady)
        return Waiting;
    const u64 start = TimeUS();
    progress.resize(rc_client_progress_size(Client));
    if (progress.empty() || rc_client_serialize_progress_sized(Client, progress.data(), progress.size()) != RC_OK)
        progress.clear();
    LogPrint("achievements: %zu bytes of progress for the state in %.1f ms\n", progress.size(),
             (TimeUS() - start) / 1000.0);
    return progress;
}

void Achievements::OnStateLoaded(const u8* progress, u32 size)
{
    Waiting.clear();
    if (!GameReady)
    {
        if (Console && progress)
            Waiting.assign(progress, progress + size);
        WaitedFrames = 0;
        HideIndicators();
        return;
    }
    // rcheevos tells which of those under way go and come, not which stay.
    Corner.Moved = {};
    // Without any they start over, so that nothing counts that did not happen
    // in this state. rcheevos does the same with what it cannot use, and with
    // each achievement that was changed on the site since.
    const u64 start = TimeUS();
    const int result = rc_client_deserialize_progress_sized(Client, progress, progress ? size : 0);
    LogPrint("achievements: the state has %u bytes of progress; %s in %.1f ms\n", progress ? size : 0,
             !progress || result != RC_OK ? "they start over" : "they go on from there", (TimeUS() - start) / 1000.0);
}

void Achievements::Tick()
{
    if (TakingIn)
        return;
    mutexLock(&Lock);
    size_t count = Done.size(); // not what comes in meanwhile
    mutexUnlock(&Lock);
    for (; count; count--)
    {
        mutexLock(&Lock);
        std::unique_ptr<Call> call = std::move(Done.front());
        Done.pop_front();
        // The game's achievements: 193 ms for a set of 1.1 MB at 1100 MHz.
        const bool set = Running && call->Name == "achievementsets" && call->Status == 200;
        if (set)
        {
            Set = std::move(call);
            TakingIn = true;
            condvarWakeOne(&Wake);
        }
        mutexUnlock(&Lock);
        if (set)
            return;
        Deliver(*call);
    }

    if (PicturesDue)
    {
        PicturesDue = false;
        Pictures.Open(PicturesPath(Hashes[HashIndex]));
        // All of them, for a start without a connection.
        if (!CardOnly)
        {
            std::vector<std::string> urls;
            for (const Section& section : GetList().Sections)
                for (const Item& item : section.Items)
                    urls.push_back(item.Url);
            Pictures.Fetch(std::move(urls));
        }
    }
    if (TryNextHash && Console)
    {
        TryNextHash = false;
        HashIndex++;
        rc_client_begin_load_game(Client, Hashes[HashIndex].c_str(), OnGameLoaded, this);
    }
    if (RetryAtMS && TimeMS() >= RetryAtMS)
        Begin();
    if (!Unsent.empty() && !KeptUnderWay && TimeMS() >= KeptAtMS)
        SendKept();
    if (Client)
        rc_client_idle(Client); // what rcheevos sends again
    if (Frames && TimeMS() - FramesAt >= kReportMS)
        LogFrameTimes();
    TickLook();
}

bool Achievements::TakeMessage(Message& message)
{
    if (TakingIn || Messages.empty())
        return false;
    message = std::move(Messages.front());
    Messages.pop_front();
    return true;
}

// --------------------------------------------------------------------- List

Achievements::GameState Achievements::GetGameState() const
{
    if (!Console || Hashes.empty())
        return GameState::None;
    if (User.Now == Account::State::LoggedOut)
        return GameState::LoggedOut;
    if (!Enabled)
        return GameState::Off;
    if (TakingIn)
        return GameState::Loading;
    if (GameReady)
    {
        const rc_client_game_t* game = rc_client_get_game_info(Client);
        return game && game->id > kOtherVersionID ? GameState::OtherVersion : GameState::Ready;
    }
    if (NotKnown)
        return GameState::Unknown;
    return Retries ? GameState::Waiting : GameState::Loading;
}

const Achievements::Indicators& Achievements::GetIndicators()
{
    static const Indicators none;
    if (!GameReady)
        return none;
    auto picture = [&](Indicator& i) {
        if (!i.Badge || i.Badge->Failed)
            i.Badge = Pictures.Get(i.Url);
    };
    for (Indicator& i : Corner.UnderWay)
        picture(i);
    if (Corner.Moved.ID)
        picture(Corner.Moved);
    return Corner;
}

// The picture of an achievement in its colors (a locked one is gray).
static std::string PictureUrl(const rc_client_achievement_t& achievement)
{
    char url[256];
    if (rc_client_achievement_get_image_url(&achievement, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED, url, sizeof(url)) !=
        RC_OK)
        return "";
    return url;
}

Achievements::List Achievements::GetList()
{
    List out;
    out.State = GetGameState();
    if (out.State != GameState::Ready)
        return out;
    if (const rc_client_game_t* game = rc_client_get_game_info(Client); game && game->title)
        out.Game = game->title;

    rc_client_achievement_list_t* list = rc_client_create_achievement_list(
        Client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_PROGRESS);
    if (!list)
        return out;
    for (u32 b = 0; b < list->num_buckets; b++)
    {
        const rc_client_achievement_bucket_t& bucket = list->buckets[b];
        Section section;
        Section unsent; // of those unlocked before: kept on the card
        const auto name = [&](const char* text, int order) {
            section.Name = text;
            section.Order = order;
        };
        switch (bucket.bucket_type)
        {
        case RC_CLIENT_ACHIEVEMENT_BUCKET_ACTIVE_CHALLENGE: name("Under way", 0); break;
        case RC_CLIENT_ACHIEVEMENT_BUCKET_RECENTLY_UNLOCKED: name("Just unlocked", 1); break;
        case RC_CLIENT_ACHIEVEMENT_BUCKET_ALMOST_THERE: name("Almost there", 2); break;
        case RC_CLIENT_ACHIEVEMENT_BUCKET_UNSYNCED: name("Not sent yet", 3); break;
        case RC_CLIENT_ACHIEVEMENT_BUCKET_UNLOCKED: name("Unlocked", 4); break;
        case RC_CLIENT_ACHIEVEMENT_BUCKET_UNSUPPORTED: name("Not supported", 6); break;
        default: name("Locked", 5); break;
        }
        if (bucket.subset_id)
            if (const rc_client_subset_t* set = rc_client_get_subset_info(Client, bucket.subset_id); set && set->title)
                section.Set = set->title;
        for (u32 i = 0; i < bucket.num_achievements; i++)
        {
            const rc_client_achievement_t& a = *bucket.achievements[i];
            if (a.id >= kServerNoteID)
                continue;
            Item item;
            item.Title = a.title ? a.title : "";
            item.Description = a.description ? a.description : "";
            item.Url = PictureUrl(a);
            item.Points = a.points;
            item.Unlocked = a.unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE;
            if (item.Unlocked)
                item.UnlockedAt = a.unlock_time > 0 ? (u64)a.unlock_time : 0;
            else
                item.Progress = a.measured_progress;
            const bool waits = section.Order == 4 && FindUnsent(a.id, UserName);
            out.Count++;
            out.Points += a.points;
            if (item.Unlocked)
            {
                out.Unlocked++;
                out.PointsUnlocked += a.points;
            }
            (waits ? unsent : section).Items.push_back(std::move(item));
        }
        unsent.Name = "Not sent yet";
        unsent.Order = 3;
        unsent.Set = section.Set;
        for (Section* s : {&unsent, &section})
        {
            if (s->Items.empty())
                continue;
            // rcheevos may have some that are not sent yet as well.
            const auto same = std::find_if(out.Sections.begin(), out.Sections.end(), [&](const Section& o) {
                return o.Order == s->Order && o.Set == s->Set;
            });
            if (same == out.Sections.end())
                out.Sections.push_back(std::move(*s));
            else
                for (Item& item : s->Items)
                    same->Items.push_back(std::move(item));
        }
    }
    rc_client_destroy_achievement_list(list);

    Arrange(out);
    return out;
}

void Achievements::Arrange(List& list)
{
    // rcheevos has the unlocked ones last. Here they come before the locked
    // ones; one set after the other, what all sets share first.
    std::vector<std::string> sets;
    auto set = [&](const Section& section) {
        if (section.Set.empty())
            return (size_t)0;
        const auto at = std::find(sets.begin(), sets.end(), section.Set);
        return (size_t)(at - sets.begin()) + 1;
    };
    for (const Section& section : list.Sections)
        if (set(section) > sets.size())
            sets.push_back(section.Set);
    std::stable_sort(list.Sections.begin(), list.Sections.end(), [&](const Section& a, const Section& b) {
        return std::make_pair(set(a), a.Order) < std::make_pair(set(b), b.Order);
    });
}

std::string Achievements::PointsText(u32 points)
{
    return points == 1 ? std::string(T("1 point")) : TF("%u points", points);
}

// ------------------------------------------------------ rcheevos's callbacks

u32 Achievements::ReadMemory(u32 address, u8* buffer, u32 count, rc_client_t* client)
{
    Achievements& a = *Self(client);
    const melonDS::NDS* nds = a.Console;
    if (!nds)
        return 0;
    a.Reads++;
    const u8* memory;
    u32 size;
    if (address < kDTCMAddress)
    {
        memory = nds->MainRAM;
        size = kMainRAMSize;
    }
    else
    {
        memory = nds->ARM9.DTCM;
        size = melonDS::DTCMPhysicalSize;
        address -= kDTCMAddress;
    }
    if (address >= size || count > size - address)
        return 0;
    // Mostly 1, 2 or 4 bytes, a thousand times a frame.
    switch (count)
    {
    case 1: buffer[0] = memory[address]; break;
    case 2: memcpy(buffer, memory + address, 2); break;
    case 4: memcpy(buffer, memory + address, 4); break;
    default: memcpy(buffer, memory + address, count); break;
    }
    return count;
}

void Achievements::OnLogMessage(const char* message, const rc_client_t*)
{
    LogPrint("achievements: %s\n", message);
}

void Achievements::OnEvent(const rc_client_event_t* event, rc_client_t* client)
{
    Achievements& a = *Self(client);
    if (a.Stopping)
        return;
    switch (event->type)
    {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
    {
        const rc_client_achievement_t& e = *event->achievement;
        LogPrint("achievements: unlocked %u \"%s\" (%u points)\n", e.id, e.title, e.points);
        if (e.id >= kServerNoteID)
        {
            a.Say(e.title);
            break;
        }
        if (a.Corner.Moved.ID == e.id)
            a.Corner.Moved = {};
        a.Messages.push_back({e.title, true, PointsText(e.points), a.Pictures.Get(PictureUrl(e))});
        break;
    }
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
    {
        const rc_client_achievement_t& e = *event->achievement;
        a.Moves++;
        // The picture asked for before stays with it.
        auto badge = a.Corner.Moved.ID == e.id ? a.Corner.Moved.Badge : nullptr;
        a.Corner.Moved = {e.id, e.measured_progress, e.measured_percent, PictureUrl(e), badge};
        break;
    }
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_HIDE:
        a.Corner.Moved = {};
        break;
    case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW:
    case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_HIDE:
    {
        const rc_client_achievement_t& e = *event->achievement;
        auto& list = a.Corner.UnderWay;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Indicator& i) { return i.ID == e.id; }),
                   list.end());
        if (event->type == RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW && e.id < kServerNoteID)
        {
            a.Starts++;
            list.push_back({e.id, "", 0, PictureUrl(e), nullptr});
        }
        break;
    }
    case RC_CLIENT_EVENT_GAME_COMPLETED:
        LogPrint("achievements: all of them unlocked\n");
        a.Say(T("All achievements of this game are unlocked"));
        break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
        LogPrint("achievements: the server refused %s of %u (%d): %s\n", event->server_error->api,
                 event->server_error->related_id, event->server_error->result,
                 event->server_error->error_message ? event->server_error->error_message : "");
        if (a.Answer != Verdict::LoggedOut) // Deliver says that
            a.Say(T("RetroAchievements did not accept an achievement"));
        break;
    case RC_CLIENT_EVENT_DISCONNECTED:
        a.SentAgain = false;
        a.Say(T("No connection: what you unlock is sent later"));
        break;
    case RC_CLIENT_EVENT_RECONNECTED:
        if (a.SentAgain) // else SendKept was faster, and has told
            a.Say(T("Connected again: your achievements were sent"));
        a.SentAgain = false;
        break;
    default:
        break;
    }
}

void Achievements::OnServerCall(const rc_api_request_t* request,
                                void (*callback)(const rc_api_server_response_t*, void*), void* data,
                                rc_client_t* client)
{
    Achievements& a = *Self(client);
    auto call = std::make_unique<Call>();
    call->Url = request->url;
    if (request->post_data)
        call->Post = request->post_data;
    if (request->content_type)
        call->ContentType = request->content_type;
    call->Name = RequestName(request->url, request->post_data);
    call->Callback = callback;
    call->Data = data;
    call->Login = a.LoginCount;
    a.PrepareCard(*call, request->post_data);
    if (call->Name == "awardachievement")
    {
        call->Unlock = (u32)strtoul(Param(request->post_data, 'a').c_str(), nullptr, 10);
        call->User = a.UserName;
        a.Unlocks++;
        if (!a.KeepUnlock(*call, request->post_data))
        {
            Wipe(call->Post);
            call->Settled = true;
            call->Status = 200;
            call->Body = "{\"Success\":true,\"AchievementID\":" + std::to_string(call->Unlock) + "}";
        }
    }
    a.Ask(std::move(call));
}

void Achievements::Ask(std::unique_ptr<Call> call)
{
    const bool works = !call->Settled && !Stopping && StartWorker();
    mutexLock(&Lock);
    if (works)
        Queue.push_back(std::move(call));
    else
    {
        // Answered by the next Tick, or by Stop.
        if (!call->Settled)
        {
            call->Status = Stopping ? RC_API_SERVER_RESPONSE_CLIENT_ERROR : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
            call->Body = Stopping ? "The app is closing" : "The network thread did not start";
        }
        Done.push_back(std::move(call));
    }
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
}

void Achievements::Deliver(Call& call)
{
    rc_api_server_response_t response = {};
    response.body = call.Body.c_str();
    response.body_length = call.Body.size();
    response.http_status_code = call.Status;
    // Before rcheevos has it, which may send the unlock again at once.
    const bool unlock = call.Unlock && !call.Settled;
    const Verdict verdict = unlock ? TakeAnswer(call, response) : Verdict::Sent;
    const bool ended = call.Status == 401 && call.Login == LoginCount;
    if (call.On != Call::Card::Nothing)
        CardOnly = call.FromCard; // rcheevos asks the next thing from in the callback
    if (call.On == Call::Card::Session && call.Status == 200)
        KeepSession(call);
    AnswerStatus = call.Status;
    const u64 start = TimeUS();
    if (call.Callback)
    {
        if (call.Unlock)
        {
            Unlocks--;
            Answer = verdict;
            SentAgain |= unlock && verdict == Verdict::Sent;
        }
        call.Callback(&response, call.Data);
    }
    const u64 us = TimeUS() - start;
    if (call.On == Call::Card::Set && call.Status == 200 && !call.FromCard)
    {
        SetText = std::move(call.Body); // to the card once rcheevos has made a game of it
        SetHash = call.Hash;
    }
    if (call.Settled)
        LogPrint("achievements: %u needs no other try\n", call.Unlock);
    else if (call.FromCard)
        LogPrint("achievements: %s: from the card in %.1f ms, taken in in %.1f ms\n", call.Name.c_str(), call.MS,
                 us / 1000.0);
    else if (call.Status > 0)
        LogPrint("achievements: %s: HTTP %d, %zu bytes in %.0f ms, taken in in %.1f ms\n", call.Name.c_str(),
                 call.Status, call.Body.size(), call.MS, us / 1000.0);
    else
        LogPrint("achievements: %s: no answer: %s (after %.0f ms)\n", call.Name.c_str(), call.Body.c_str(), call.MS);
    Wipe(call.Body); // the login's has the token
    Wipe(call.CardText);
    if (ended && call.Login == LoginCount && User.Now == Account::State::LoggedIn)
        EndLogin();
    if (!call.Callback)
        AfterKept(verdict);
}

// Waits until the thread is done with rcheevos.
void Achievements::Settle()
{
    while (TakingIn)
        svcSleepThread(1'000'000);
}

// ------------------------------------------------------------------- Thread

bool Achievements::StartWorker()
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
        LogPrint("achievements: cannot start the thread (0x%x)\n", rc);
        return false;
    }
    RegisterThread("achieve", Worker.handle, core);
    Running = true;
    return true;
}

void Achievements::StopWorker()
{
    if (!Running)
        return;
    mutexLock(&Lock);
    Quit = true;
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
    // Again every 50 ms: a cancel that comes just before the DNS lookup it
    // is for may have no effect.
    do
    {
        Cancel.Cancel();
        mutexLock(&Lock);
        if (LookNow)
            LookNow->Cancel.Cancel();
        mutexUnlock(&Lock);
    }
    while (waitSingleHandle(Worker.handle, 50'000'000) == KERNELRESULT(TimedOut));
    threadWaitForExit(&Worker);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
}

void Achievements::ThreadEntry(void* arg)
{
    static_cast<Achievements*>(arg)->Run();
}

void Achievements::Run()
{
    std::unique_ptr<Http::Client> client; // while there is something to ask
    mutexLock(&Lock);
    while (!Quit)
    {
        if (UnsentDue) // before the unlock itself is sent
        {
            const std::string text = UnsentText;
            UnsentDue = false;
            mutexUnlock(&Lock);
            WriteUnsent(text);
            mutexLock(&Lock);
            continue;
        }
        if (!Writes.empty())
        {
            const auto next = Writes.extract(Writes.begin());
            mutexUnlock(&Lock);
            WriteCard(next.key(), next.mapped());
            mutexLock(&Lock);
            continue;
        }
        if (Set)
        {
            std::unique_ptr<Call> set = std::move(Set);
            mutexUnlock(&Lock);
            Deliver(*set);
            set.reset();
            TakingIn = false;
            mutexLock(&Lock);
            continue;
        }
        if (Queue.empty() && LookDue)
        {
            LookNow = std::move(LookDue);
            mutexUnlock(&Lock);
            if (!client)
                client = std::make_unique<Http::Client>();
            DoLook(*client, *LookNow);
            mutexLock(&Lock);
            LookNow.reset();
            continue;
        }
        if (Queue.empty())
        {
            if (!client)
                condvarWait(&Wake, &Lock);
            else if (R_FAILED(condvarWaitTimeout(&Wake, &Lock, kIdleNS)) && Queue.empty() && !UnsentDue &&
                     Writes.empty() && !LookDue)
            {
                mutexUnlock(&Lock);
                client.reset();
                mutexLock(&Lock);
            }
            continue;
        }
        std::unique_ptr<Call> call = std::move(Queue.front());
        Queue.pop_front();
        mutexUnlock(&Lock);
        if (!client)
            client = std::make_unique<Http::Client>();
        Perform(*client, *call);
        mutexLock(&Lock);
        Done.push_back(std::move(call));
    }
    mutexUnlock(&Lock);
}

void Achievements::Perform(Http::Client& client, Call& call)
{
    if (call.CardFirst && AnswerFromCard(call))
    {
        Wipe(call.Post);
        return;
    }
    const u64 start = TimeUS();
    call.Status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR; // no answer
    if (!Network::MayBeOnline())
        call.Body = "The Switch is offline";
    else
    {
        Http::Request request;
        Http::Response response;
        request.Url = std::move(call.Url);
        request.IsPost = !call.Post.empty();
        request.PostData = std::move(call.Post);
        if (!call.ContentType.empty())
            request.Headers.push_back("Content-Type: " + call.ContentType);
        request.Cancel = call.End ? call.End : &Cancel;
        client.Perform(request, response);
        Wipe(request.PostData);
        Wipe(request.Url);
        if (response.Curl == 0)
        {
            call.Status = (int)response.Status;
            call.Body = std::move(response.Body);
        }
        else
            call.Body = response.Error;
    }
    Wipe(call.Post);
    call.MS = (TimeUS() - start) / 1000.0;
    if (call.On != Call::Card::Nothing && (GoesAway(call.Status) || call.Status >= 500) && !Cancel.Cancelled())
    {
        const std::string why = call.Status > 0 ? "HTTP " + std::to_string(call.Status) : call.Body;
        const double tried = call.MS;
        if (AnswerFromCard(call))
            LogPrint("achievements: %s: %s (after %.0f ms)\n", call.Name.c_str(), why.c_str(), tried);
    }
}

void Achievements::Stop()
{
    Pictures.Stop();
    Ending = true;
    LookAt("");
    StopGame();
    const u64 start = TimeMS();
    while (Unlocks > 0 && TimeMS() - start < kExitWaitMS)
    {
        Tick();
        svcSleepThread(10'000'000);
    }
    if (Unlocks > 0)
        LogPrint("achievements: %d unlocks could not be sent before the end\n", Unlocks);
    Settle();

    Stopping = true;
    StopWorker();
    // rcheevos frees what belongs to a request when its answer comes.
    for (;;)
    {
        std::unique_ptr<Call> call;
        if (!Done.empty())
        {
            call = std::move(Done.front());
            Done.pop_front();
        }
        else if (!Queue.empty())
        {
            call = std::move(Queue.front());
            Queue.pop_front();
        }
        else
            break;
        // An unlock that did get its answer is not to be sent once more.
        if (!call->Unlock || call->Status <= 0)
        {
            call->Status = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
            call->Body = "The app is closing";
        }
        Deliver(*call);
    }
    if (Client)
        rc_client_destroy(Client);
    Client = nullptr;
    if (const std::string text = CountUnsent(); UnsentDue || text != UnsentText)
    {
        UnsentDue = false;
        UnsentText = text;
        WriteUnsent(text);
    }
    for (const auto& [path, text] : Writes)
        WriteCard(path, text);
    Writes.clear();
    NoneLive();
    if (!Unsent.empty())
        LogPrint("achievements: %zu are kept to be sent another time\n", Unsent.size());
    Ending = Stopping = false;
}

// ------------------------------------------------- A game that does not run

Achievements::Look::~Look()
{
    Wipe(Token);
}

void Achievements::LookAt(const std::string& rom, const std::string& bios7)
{
    if (rom == LookRom)
        return;
    EndLook();
    LookRom = rom;
    LookBios7 = bios7;
    LookAgainMS = 0;
    LookRetries = 0;
    if (!rom.empty())
        StartLook();
}

void Achievements::EndLook()
{
    if (Looking)
    {
        Looking->Over = true;
        Looking->Cancel.Cancel();
        Looking.reset();
    }
    mutexLock(&Lock);
    LookDue.reset();
    mutexUnlock(&Lock);
}

void Achievements::StartLook()
{
    EndLook();
    auto look = std::make_shared<Look>();
    look->Login = LoginCount;
    look->Then = User.Now;
    look->Now.State = User.Now == Account::State::LoggedOut ? GameState::LoggedOut
                      : LookRetries                         ? GameState::Waiting
                                                            : GameState::Loading;
    look->News = !LookRetries;
    Looking = look;
    if (User.Now != Account::State::LoggedIn || Token.empty() || Ending)
        return;
    look->Rom = LookRom;
    look->Bios7 = LookBios7;
    look->User = UserName;
    look->Token = Token;
    for (const Kept& kept : Unsent)
        if (SameUser(kept.User, UserName))
            look->Kept[kept.ID] = kept.At;
    if (!StartWorker())
        return;
    mutexLock(&Lock);
    LookDue = look;
    condvarWakeOne(&Wake);
    mutexUnlock(&Lock);
}

void Achievements::TickLook()
{
    mutexLock(&Lock);
    // Again each time: a cancel just before a DNS lookup may have no effect.
    if (LookNow && LookNow->Over)
        LookNow->Cancel.Cancel();
    const bool refused = Looking && Looking->Refused;
    const bool waiting = Looking && Looking->Now.State == GameState::Waiting && LookNow != Looking && LookDue != Looking;
    if (refused)
        Looking->Refused = false;
    mutexUnlock(&Lock);
    if (refused && Looking->Login == LoginCount && User.Now == Account::State::LoggedIn)
        EndLogin();
    if (Looking && (Looking->Login != LoginCount || Looking->Then != User.Now))
    {
        LookAgainMS = 0;
        LookRetries = 0;
        StartLook(); // logged in or out since then
        return;
    }
    if (!waiting)
        return;
    if (!LookAgainMS)
        LookAgainMS = TimeMS() + kRetryMS[std::min<size_t>(LookRetries, std::size(kRetryMS) - 1)];
    else if (TimeMS() >= LookAgainMS)
    {
        LookAgainMS = 0;
        LookRetries++;
        StartLook();
    }
}

bool Achievements::TakeLook(List& list)
{
    if (!Looking)
        return false;
    mutexLock(&Lock);
    const bool news = Looking->News;
    if (news)
        list = Looking->Now;
    Looking->News = false;
    mutexUnlock(&Lock);
    if (news && list.State == GameState::Ready)
        Pictures.Open(PicturesPath(list.Hash));
    return news;
}

void Achievements::Show(Look& look, List list)
{
    mutexLock(&Lock);
    if (!(look.Now == list))
    {
        look.Now = std::move(list);
        look.News = true;
    }
    mutexUnlock(&Lock);
}

// False when that is the end of it: no answer, or none that is of use.
bool Achievements::AskFor(Http::Client& client, Look& look, rc_api_request_t& request, const char* name, Call& call)
{
    call = Call();
    call.Name = name;
    call.Url = request.url;
    if (request.post_data)
        call.Post = request.post_data;
    if (request.content_type)
        call.ContentType = request.content_type;
    call.End = &look.Cancel;
    rc_api_destroy_request(&request);
    if (look.Over)
        return false;
    Perform(client, call);
    if (look.Over)
        return false;
    if (call.Status > 0)
        LogPrint("achievements: a look: %s: HTTP %d, %zu bytes in %.0f ms\n", name, call.Status, call.Body.size(), call.MS);
    else
        LogPrint("achievements: a look: %s: no answer: %s (after %.0f ms)\n", name, call.Body.c_str(), call.MS);
    if (call.Status == 401)
    {
        mutexLock(&Lock);
        look.Refused = true;
        mutexUnlock(&Lock);
    }
    return call.Status == 200 || call.Status == 404;
}

void Achievements::DoLook(Http::Client& client, Look& look)
{
    // The unlocked ones of a set, and when.
    using Unlocks = std::map<u32, u64>;
    // The list, as GetList has it for a game that runs; false when the text
    // is not a set of achievements.
    struct Sets
    {
        rc_api_fetch_game_sets_response_t R = {};
        bool Good = false, Unknown = false;
        Sets(const std::string& body, int status)
        {
            rc_api_server_response_t response = {};
            response.body = body.c_str();
            response.body_length = body.size();
            response.http_status_code = status;
            const int result = rc_api_process_fetch_game_sets_server_response(&R, &response);
            Good = result == RC_OK && R.response.succeeded && R.id != 0;
            Unknown = result == RC_NOT_FOUND || (result == RC_OK && R.response.succeeded && R.id == 0);
        }
        ~Sets() { rc_api_destroy_fetch_game_sets_response(&R); }
        Sets(const Sets&) = delete;
        Sets& operator=(const Sets&) = delete;
    };
    auto listOf = [&](const std::string& hash, const Sets& sets, const Unlocks& unlocked) {
        List list;
        list.State = sets.R.id > kOtherVersionID ? GameState::OtherVersion : GameState::Ready;
        if (list.State != GameState::Ready)
            return list;
        list.Hash = hash;
        list.Game = sets.R.title ? sets.R.title : "";
        for (u32 s = 0; s < sets.R.num_sets; s++)
        {
            const rc_api_achievement_set_definition_t& set = sets.R.sets[s];
            Section sections[] = {{"Not sent yet", 3}, {"Unlocked", 4}, {"Locked", 5}};
            for (u32 i = 0; i < set.num_achievements; i++)
            {
                const rc_api_achievement_definition_t& a = set.achievements[i];
                if (a.category != RC_ACHIEVEMENT_CATEGORY_CORE || a.id >= kServerNoteID)
                    continue;
                Item item;
                item.Title = a.title ? a.title : "";
                item.Description = a.description ? a.description : "";
                item.Url = a.badge_url ? a.badge_url : "";
                item.Points = a.points;
                const auto kept = look.Kept.find(a.id);
                const auto known = unlocked.find(a.id);
                item.Unlocked = kept != look.Kept.end() || known != unlocked.end();
                list.Count++;
                list.Points += a.points;
                if (item.Unlocked)
                {
                    item.UnlockedAt = kept != look.Kept.end() ? kept->second : known->second;
                    list.Unlocked++;
                    list.PointsUnlocked += a.points;
                }
                sections[kept != look.Kept.end() ? 0 : item.Unlocked ? 1 : 2].Items.push_back(std::move(item));
            }
            for (Section& section : sections)
            {
                if (section.Items.empty())
                    continue;
                if (sets.R.num_sets > 1 && set.title && section.Order != 3)
                    section.Set = set.title;
                list.Sections.push_back(std::move(section));
            }
        }
        Arrange(list);
        return list;
    };

    const std::vector<std::string> hashes = HashesOfRom(look.Rom, look.Bios7);
    if (look.Over)
        return;
    List note;
    if (hashes.empty())
    {
        note.State = GameState::Unknown;
        Show(look, note);
        return;
    }

    // What an earlier start of the game left on the card.
    bool shown = false;
    std::map<std::string, Unlocks> dates; // by the hash; the server does not tell them here
    for (const std::string& hash : hashes)
    {
        const std::string setPath = SetPath(hash), sessionPath = SessionPath(hash, look.User);
        RecoverFile(setPath);
        RecoverFile(sessionPath);
        std::string set, session;
        if (!ReadWhole(setPath, set) || !ReadWhole(sessionPath, session) ||
            session.compare(0, strlen(kSessionHead), kSessionHead) != 0)
            continue;
        ReadUnlocks(session, [&](u32 id, u64 at, bool) { dates[hash].emplace(id, at); });
        const Sets sets(set, 200);
        if (!sets.Good || shown)
            continue;
        Show(look, listOf(hash, sets, dates[hash]));
        shown = true;
    }

    Call call;
    size_t unknown = 0;
    for (const std::string& hash : hashes)
    {
        rc_api_fetch_game_sets_request_t ask = {};
        ask.username = look.User.c_str();
        ask.api_token = look.Token.c_str();
        ask.game_hash = hash.c_str();
        rc_api_request_t request;
        if (rc_api_init_fetch_game_sets_request(&request, &ask) != RC_OK ||
            !AskFor(client, look, request, "achievementsets", call))
            break;
        const Sets sets(call.Body, call.Status);
        if (sets.Unknown)
        {
            unknown++;
            continue;
        }
        if (!sets.Good)
            break;
        if (sets.R.id > kOtherVersionID) // nothing to unlock
        {
            Show(look, listOf(hash, sets, {}));
            return;
        }

        Unlocks unlocked;
        std::set<u32> asked; // most games have one set
        bool all = true;
        for (u32 s = 0; s < sets.R.num_sets && all; s++)
        {
            const u32 game = sets.R.sets[s].game_id ? sets.R.sets[s].game_id : sets.R.id;
            if (!sets.R.sets[s].num_achievements || !asked.insert(game).second)
                continue;
            rc_api_fetch_user_unlocks_request_t which = {};
            which.username = look.User.c_str();
            which.api_token = look.Token.c_str();
            which.game_id = game;
            rc_api_fetch_user_unlocks_response_t have = {};
            all = rc_api_init_fetch_user_unlocks_request(&request, &which) == RC_OK &&
                  AskFor(client, look, request, "unlocks", call);
            if (!all)
                break;
            rc_api_server_response_t response = {};
            response.body = call.Body.c_str();
            response.body_length = call.Body.size();
            response.http_status_code = call.Status;
            all = rc_api_process_fetch_user_unlocks_server_response(&have, &response) == RC_OK && have.response.succeeded;
            for (u32 i = 0; all && i < have.num_achievement_ids; i++)
            {
                const auto date = dates[hash].find(have.achievement_ids[i]);
                unlocked[have.achievement_ids[i]] = date == dates[hash].end() ? 0 : date->second;
            }
            rc_api_destroy_fetch_user_unlocks_response(&have);
        }
        if (!all)
            break;
        Show(look, listOf(hash, sets, unlocked));
        return;
    }
    if (look.Over || shown)
        return;
    note.State = unknown == hashes.size() ? GameState::Unknown : GameState::Waiting;
    Show(look, note);
}

// --------------------------------------------------------------------- Hash

std::string Achievements::HashROM(const u8* rom, u32 length)
{
    char hash[33] = {};
    rc_hash_iterator_t iterator;
    rc_hash_initialize_iterator(&iterator, "game.nds", rom, length);
    const bool ok = rc_hash_generate(hash, RC_CONSOLE_NINTENDO_DS, &iterator) != 0;
    rc_hash_destroy_iterator(&iterator);
    return ok ? hash : "";
}

}

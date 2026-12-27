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
#include "SafeFile.h"
#include "Util.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>

#include "rc_client.h"
#include "rc_consoles.h"
#include "rc_hash.h"

namespace Switch2
{

namespace
{

constexpr const char* kAccountName = "retroachievements.txt";
constexpr const char* kAccountHead = "melonDS NX2 RetroAchievements 1";

constexpr size_t kStackSize = 0x40000; // curl
constexpr int kPriority = 0x3B;        // as the save writer: below every emulation thread
// The connection closes after this long without a request: longer than the
// two minutes between rcheevos's pings.
constexpr u64 kIdleNS = 150'000'000'000;
constexpr u64 kExitWaitMS = 5000; // for an unlock under way
constexpr u64 kRetryMS[] = {10000, 20000, 40000, 80000, 120000};
constexpr u64 kReportMS = 60000;

// From here on they are no achievements but notes of the server's, such as
// "Warning: Unknown Emulator" (RC_CLIENT_ACHIEVEMENT_WARNING_ID).
constexpr u32 kServerNoteID = 101000001;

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

// The value of r in "r=login2&u=...", the server's name for the request.
std::string RequestName(const char* url, const char* post)
{
    const char* query = url ? strchr(url, '?') : nullptr;
    for (const char* text : {post, query})
    {
        for (const char* p = text; p && *p; p++)
        {
            if (p[0] != 'r' || p[1] != '=' || (p != text && p[-1] != '&' && p[-1] != '?'))
                continue;
            const size_t length = strcspn(p + 2, "&");
            return std::string(p + 2, std::min<size_t>(length, 32));
        }
    }
    return "?";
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
    Wipe(Token);
    User.Now = Account::State::LoggedOut;
    User.Problem.clear();
    WriteAccount(); // the name only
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
        Begin();
    else
    {
        RetryAtMS = 0;
        Retries = 0;
        GameReady = false;
        if (Client)
            rc_client_unload_game(Client);
        HideIndicators();
    }
}

void Achievements::StartGame(melonDS::NDS* nds, const std::vector<std::string>& hashes)
{
    StopGame();
    Console = nds;
    Hashes = hashes;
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
    GameReady = TryNextHash = NotKnown = false;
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
    if (!Enabled || Stopping || !Console || Hashes.empty() || Token.empty() ||
        User.Now != Account::State::LoggedIn || !EnsureClient())
        return;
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
        LogPrint("achievements: logged in with the kept login\n");
        const rc_client_user_t* user = rc_client_get_user_info(client);
        if (user && user->display_name && a.User.Name != user->display_name)
        {
            a.User.Name = user->display_name;
            a.WriteAccount();
        }
        return;
    }
    LogPrint("achievements: the kept login did not work (%d)\n", result);
    if (LoginRefused(result))
    {
        Wipe(a.Token);
        a.User.Now = Account::State::LoggedOut;
        a.User.Problem = T("The login is no longer valid. Log in again.");
        a.WriteAccount();
        a.Say(T("RetroAchievements: log in again in Settings"));
    }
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
        a.RetryLater();
        return;
    }

    a.GameReady = true;
    a.Retries = 0;
    a.Frames = 0;
    a.Reads = 0;
    a.FrameTicks = a.FrameTicksMax = 0;
    a.FramesAt = TimeMS();
    const rc_client_game_t* game = rc_client_get_game_info(client);
    rc_client_user_game_summary_t summary = {};
    rc_client_get_user_game_summary(client, &summary);
    LogPrint("achievements: game %u \"%s\" (hash %zu of %zu): %u of %u unlocked, %u not supported\n", game->id,
             game->title, a.HashIndex + 1, a.Hashes.size(), summary.num_unlocked_achievements,
             summary.num_core_achievements, summary.num_unsupported_achievements);
    if (summary.num_core_achievements)
        a.Say(TF("%s: %u of %u achievements", game->title, summary.num_unlocked_achievements,
                 summary.num_core_achievements));
    else
        a.Say(TF("%s has no achievements yet", game->title));
}

void Achievements::Frame()
{
    if (!GameReady)
        return;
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
    if (GameReady)
        rc_client_reset(Client);
    HideIndicators();
}

void Achievements::OnStateLoaded()
{
    // The state says nothing about how far the achievements were: they start
    // over, so that nothing counts that did not happen in this state.
    if (GameReady)
        rc_client_deserialize_progress_sized(Client, nullptr, 0);
    HideIndicators();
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

    if (TryNextHash && Console)
    {
        TryNextHash = false;
        HashIndex++;
        rc_client_begin_load_game(Client, Hashes[HashIndex].c_str(), OnGameLoaded, this);
    }
    if (RetryAtMS && TimeMS() >= RetryAtMS)
        Begin();
    if (Client)
        rc_client_idle(Client); // what rcheevos sends again
    if (Frames && TimeMS() - FramesAt >= kReportMS)
        LogFrameTimes();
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
        return GameState::Ready;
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
            item.Points = a.points;
            item.Unlocked = a.unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE;
            if (item.Unlocked)
                item.UnlockedAt = a.unlock_time > 0 ? (u64)a.unlock_time : 0;
            else
                item.Progress = a.measured_progress;
            out.Count++;
            out.Points += a.points;
            if (item.Unlocked)
            {
                out.Unlocked++;
                out.PointsUnlocked += a.points;
            }
            section.Items.push_back(std::move(item));
        }
        if (!section.Items.empty())
            out.Sections.push_back(std::move(section));
    }
    rc_client_destroy_achievement_list(list);

    // rcheevos has the unlocked ones last. Here they come before the locked
    // ones; one set after the other, what all sets share first.
    std::vector<std::string> sets;
    auto set = [&](const Section& section) {
        if (section.Set.empty())
            return (size_t)0;
        const auto at = std::find(sets.begin(), sets.end(), section.Set);
        return (size_t)(at - sets.begin()) + 1;
    };
    for (const Section& section : out.Sections)
        if (set(section) > sets.size())
            sets.push_back(section.Set);
    std::stable_sort(out.Sections.begin(), out.Sections.end(), [&](const Section& a, const Section& b) {
        return std::make_pair(set(a), a.Order) < std::make_pair(set(b), b.Order);
    });
    return out;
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

// The picture of an achievement in its colors (a locked one is gray).
static std::string PictureUrl(const rc_client_achievement_t& achievement)
{
    char url[256];
    if (rc_client_achievement_get_image_url(&achievement, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED, url, sizeof(url)) !=
        RC_OK)
        return "";
    return url;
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
        a.Say(T("RetroAchievements did not accept an achievement"));
        break;
    case RC_CLIENT_EVENT_DISCONNECTED:
        a.Say(T("No connection: what you unlock is sent later"));
        break;
    case RC_CLIENT_EVENT_RECONNECTED:
        a.Say(T("Connected again: your achievements were sent"));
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
    call->Unlock = call->Name == "awardachievement";
    if (call->Unlock)
        a.Unlocks++;

    const bool works = !a.Stopping && a.StartWorker();
    mutexLock(&a.Lock);
    if (works)
        a.Queue.push_back(std::move(call));
    else
    {
        // Answered by the next Tick, or by Stop.
        call->Status = a.Stopping ? RC_API_SERVER_RESPONSE_CLIENT_ERROR : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
        call->Body = a.Stopping ? "The app is closing" : "The network thread did not start";
        a.Done.push_back(std::move(call));
    }
    condvarWakeOne(&a.Wake);
    mutexUnlock(&a.Lock);
}

void Achievements::Deliver(Call& call)
{
    rc_api_server_response_t response = {};
    response.body = call.Body.c_str();
    response.body_length = call.Body.size();
    response.http_status_code = call.Status;
    if (call.Unlock)
        Unlocks--;
    const u64 start = TimeUS();
    call.Callback(&response, call.Data);
    const u64 us = TimeUS() - start;
    if (call.Status > 0)
        LogPrint("achievements: %s: HTTP %d, %zu bytes in %.0f ms, taken in in %.1f ms\n", call.Name.c_str(),
                 call.Status, call.Body.size(), call.MS, us / 1000.0);
    else
        LogPrint("achievements: %s: no answer: %s (after %.0f ms)\n", call.Name.c_str(), call.Body.c_str(), call.MS);
    Wipe(call.Body); // the login's has the token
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
        Cancel.Cancel();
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
        request.Cancel = &Cancel;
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
}

void Achievements::Stop()
{
    Pictures.Stop();
    if (!Client)
        return;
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
        call->Status = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
        call->Body = "The app is closing";
        Deliver(*call);
    }
    rc_client_destroy(Client);
    Client = nullptr;
    Stopping = false;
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

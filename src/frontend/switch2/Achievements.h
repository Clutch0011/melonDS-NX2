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

#ifndef SWITCH2_ACHIEVEMENTS_H
#define SWITCH2_ACHIEVEMENTS_H

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <switch.h>

#include "Badges.h"
#include "Http.h"

struct rc_client_t;
struct rc_client_event_t;
struct rc_api_request_t;
struct rc_api_server_response_t;

namespace melonDS { class NDS; }

namespace Switch2
{

// RetroAchievements (docs/SWITCH2-ONLINE.md, section 6): the achievements
// other players made for a game, watched in the DS's memory while it runs
// and sent to the player's account at retroachievements.org. rcheevos
// (third_party) does the watching and knows the server's language; this
// class gives it the DS's memory, a connection and the account.
//
// Casual mode only: hardcore needs an approval of the emulator, and is never
// turned on. Only DS mode: the memory of a DSi game lies elsewhere.
//
// Everything runs on the main thread, the answers of the server too (Tick);
// only the waiting for them has a thread of its own. The one exception is a
// game's set of achievements, whose answer that thread takes in as well: up to
// 0.2 s (TakingIn). Without an account nothing is ever sent.
//
// A game that was started once with a connection starts without one as well:
// what the server said about it is on the SD card then (AnswerFromCard).
class Achievements
{
public:
    Achievements();
    ~Achievements() { Stop(); }
    Achievements(const Achievements&) = delete;
    Achievements& operator=(const Achievements&) = delete;

    // The account, for the settings screen.
    struct Account
    {
        enum class State
        {
            LoggedOut,
            LoggingIn,
            LoggedIn, // a login is kept; the server is asked when there is something to ask
        };
        State Now = State::LoggedOut;
        std::string Name;    // as it is shown; also after a login that ended, to start from
        std::string Problem; // why the last login did not work, for the player
        u32 Unsent = 0;      // of this account's: unlocked, but the server has not said yes to them yet
        bool operator==(const Account& o) const
        {
            return Now == o.Now && Name == o.Name && Problem == o.Problem && Unsent == o.Unsent;
        }
    };
    const Account& GetAccount() const { return User; }
    // With the password, which goes to the server once and is not kept: the
    // server gives a token in its place (retroachievements.txt in the data
    // folder; never in the log). The answer comes through GetAccount.
    void LogIn(const std::string& name, const std::string& password);
    void LogOut();

    // Settings > RetroAchievements > Achievements.
    void SetEnabled(bool on);

    // A game runs from now on, known by these hashes (HashROM: the first the
    // server knows counts). nds stays valid until StopGame.
    void StartGame(melonDS::NDS* nds, const std::vector<std::string>& hashes);
    void StopGame();
    // After each frame of the game.
    void Frame();
    // The console was reset.
    void OnReset();
    // How far the achievements are, to keep with a state of the game: rcheevos's
    // data, 120 KB for a thousand of them. Empty when there are none to watch.
    std::vector<u8> SaveProgress();
    // Another state of the game was put in, with what SaveProgress gave for it.
    // Null when the state has none: then they start over. Until the game's
    // achievements are there it waits for them, for a while.
    void OnStateLoaded(const u8* progress = nullptr, u32 size = 0);

    // Each turn of the main loop, in the menus too: the server's answers, and
    // what is due again.
    void Tick();

    // Something for the player to know, during the game.
    struct Message
    {
        std::string Text;      // one line; of an unlocked achievement its title
        bool Unlocked = false; // an achievement (UnlockCard), with the rest
        std::string Points;    // "5 points"
        std::shared_ptr<const Badges::Picture> Badge; // on its way, or null
    };
    // The next one, once.
    bool TakeMessage(Message& message);

    // What the corner of the screen shows during the game (ProgressTags).
    struct Indicator
    {
        u32 ID = 0;           // 0: none
        std::string Progress; // "184/200" or "87%"
        float Percent = 0;
        std::string Url;      // of its picture
        std::shared_ptr<const Badges::Picture> Badge;
    };
    struct Indicators
    {
        // Those whose conditions are met right now, and that can still fail
        // ("without losing a Pokemon"); the oldest first.
        std::vector<Indicator> UnderWay;
        // The one that has come further within the last two seconds.
        Indicator Moved;
    };
    // Main thread. Asks for their pictures, so only when they are shown.
    const Indicators& GetIndicators();

    // How far it is with the running game.
    enum class GameState
    {
        None,      // no game, or one without achievements here: the firmware, DSi mode
        LoggedOut,
        Off,       // in the settings
        Loading,
        Waiting,   // no connection; it is tried again
        Unknown,   // the server does not know the ROM
        OtherVersion, // it knows it as a version of the game that its achievements are not for
        Ready,
    };
    GameState GetGameState() const;

    // The game's achievements as they are now, for the in-game menu. Title
    // and Description are the server's, in English mostly.
    struct Item
    {
        std::string Title, Description;
        std::string Url;      // of its picture, in its colors
        std::string Progress; // "3/10" or "30%", empty without any
        u32 Points = 0;
        bool Unlocked = false;
        u64 UnlockedAt = 0;   // UTC, 0 when not known
        bool operator==(const Item& o) const
        {
            return Title == o.Title && Description == o.Description && Url == o.Url && Progress == o.Progress &&
                   Points == o.Points && Unlocked == o.Unlocked && UnlockedAt == o.UnlockedAt;
        }
    };
    // Some of them together, in this order: under way, just unlocked, almost
    // there, unlocked, locked.
    struct Section
    {
        const char* Name = ""; // in English (Lang.h)
        int Order = 0;
        std::string Set;       // a game may have more than one set: this one's name
        std::vector<Item> Items;
        bool operator==(const Section& o) const { return Order == o.Order && Set == o.Set && Items == o.Items; }
    };
    struct List
    {
        GameState State = GameState::None; // there is nothing else unless Ready
        std::string Game;
        std::string Hash; // the ROM's, of a look
        u32 Count = 0, Unlocked = 0, Points = 0, PointsUnlocked = 0;
        std::vector<Section> Sections;
        bool operator==(const List& o) const
        {
            return State == o.State && Game == o.Game && Count == o.Count && Sections == o.Sections;
        }
    };
    List GetList();

    // The same of a game that does not run, for the game list: rom is its file
    // (also in a zip), bios7 as for HashesOfRom. Empty: none any more. What is
    // on the card comes first, then what the server says; without an answer it
    // is asked again after a while. This only looks: to the server the game is
    // not being played.
    void LookAt(const std::string& rom, const std::string& bios7 = "");
    // How far that is, each time there is something new.
    bool TakeLook(List& list);
    // The picture at an Item's Url, of the list that was last given out: from
    // the card, or on its way from the server (Badges::Get).
    std::shared_ptr<const Badges::Picture> PictureAt(const std::string& url) { return Pictures.Get(url); }
    // "5 points".
    static std::string PointsText(u32 points);

    // At exit. An achievement on its way to the server gets a few seconds.
    void Stop();

    // What RetroAchievements knows a DS ROM by: of the file as it is, before
    // the core changes it. Empty when it is no DS ROM.
    static std::string HashROM(const u8* rom, u32 length);

private:
    // A request, and later its answer.
    struct Call
    {
        std::string Name; // the server's name for it ("login2"), for the log
        std::string Url, Post, ContentType; // Post: with the token
        void (*Callback)(const rc_api_server_response_t*, void*) = nullptr; // null: of SendKept
        void* Data = nullptr;
        u32 Unlock = 0;       // the achievement it unlocks
        std::string User;     // for whom
        int Login = 0;        // LoginCount then
        bool Settled = false; // answered here (OnServerCall)
        // What the card can answer without a connection.
        enum class Card { Nothing, Login, Set, Session } On = Card::Nothing;
        bool CardFirst = false; // there was no connection a moment ago
        bool FromCard = false;  // it did answer
        std::string Hash;       // of the ROM it is about
        std::vector<std::string> Hashes; // of the running game
        std::string CardText;   // Login: the answer; Session: unlocks the server does not know yet
        Http::Canceller* End = nullptr; // of a look: ends it as well
        int Status = 0;      // HTTP, or one of rcheevos's own
        std::string Body;    // or why there is none
        double MS = 0;
    };

    // An achievement the player unlocked, until the server has said yes to it.
    // All of them are on the SD card as well (retroachievements-unsent.txt),
    // from before the first try to send them: none is lost, however the app
    // ends. rcheevos tries again by itself while the app runs (Live); SendKept
    // sends those of an earlier run, in the library too.
    struct Kept
    {
        u32 ID = 0;
        std::string Hash;    // of the ROM
        std::string User;    // whose: sent with this account only
        u64 At = 0;          // UTC, 0: not known
        bool Live = false;
        u64 NotBeforeMS = 0; // the server's answer was of no use: not again until then
    };
    // LookAt's work, done on the thread. It has copies of all it needs, so
    // that it can still be at it when nobody waits for it any more.
    struct Look
    {
        ~Look(); // wipes the token
        std::string Rom, Bios7, User, Token;
        int Login = 0;           // LoginCount then
        Account::State Then = Account::State::LoggedOut; // User.Now then
        std::map<u32, u64> Kept; // unlocked, not sent yet: the achievement and when
        std::atomic<bool> Over{false};
        Http::Canceller Cancel;
        // Behind Lock:
        List Now;
        bool News = false, Refused = false; // Refused: the login
    };
    // What the server says to an unlock.
    enum class Verdict
    {
        Sent,      // or it was there already
        NoAnswer,  // try again soon
        Refused,   // for good
        Unclear,   // an error of the server's: kept, and tried again much later
        LoggedOut, // the login is no longer valid: kept for the next one
    };

    // rcheevos's callbacks; Self is behind its client.
    static u32 ReadMemory(u32 address, u8* buffer, u32 count, rc_client_t* client);
    static void OnServerCall(const rc_api_request_t* request, void (*callback)(const rc_api_server_response_t*, void*),
                             void* data, rc_client_t* client);
    static void OnEvent(const rc_client_event_t* event, rc_client_t* client);
    static void OnLogMessage(const char* message, const rc_client_t* client);
    static void OnLogin(int result, const char* error, rc_client_t* client, void* self);
    static void OnTokenLogin(int result, const char* error, rc_client_t* client, void* self);
    static void OnGameLoaded(int result, const char* error, rc_client_t* client, void* self);

    bool EnsureClient();
    void Begin();       // sends what is kept, then BeginGame
    void BeginGame();   // logs in if need be, and asks for the game
    void RetryLater();  // Begin again after a while
    void EndLogin();    // the server does not take it any more
    void Say(std::string text) { Messages.push_back({std::move(text)}); }
    void HideIndicators() { Corner = {}; }
    void ReadAccount();
    void WriteAccount();

    Kept* FindUnsent(u32 id, const std::string& user);
    // rcheevos was logged out: it cannot send any of them again.
    void NoneLive()
    {
        for (Kept& kept : Unsent)
            kept.Live = false;
    }
    bool KeepUnlock(const Call& call, const char* post); // false: nothing is left to send
    bool SendKept();    // the next one that is due; whether one is on its way
    void AfterKept(Verdict verdict);
    void TellKept();
    Verdict TakeAnswer(const Call& call, const rc_api_server_response_t& response);
    void ReadUnsent();
    std::string CountUnsent(); // User.Unsent; gives what the file says of them
    void UnsentChanged();      // then the file, too
    void WriteUnsent(const std::string& text);

    // On the card, for each game that was started with a connection
    // ("achievements" in the data folder): its set of achievements, as the
    // server sent it, and what the player has unlocked of it, with everything
    // unlocked since.
    static std::string SetPath(const std::string& hash);
    static std::string SessionPath(const std::string& hash, const std::string& user);
    static std::string PicturesPath(const std::string& hash); // Badges::Open
    void PrepareCard(Call& call, const char* post);
    static bool AnswerFromCard(Call& call);        // on the thread
    void KeepSession(const Call& call);            // the server's answer to "startsession"
    void AddToSession(u32 id, u64 at);
    void Write(const std::string& path, std::string text); // on the thread; empty: removes it
    static void WriteCard(const std::string& path, const std::string& text);

    // Looks: DoLook and what it calls are on the thread.
    void StartLook();
    void EndLook();
    void TickLook();
    void DoLook(Http::Client& client, Look& look);
    bool AskFor(Http::Client& client, Look& look, rc_api_request_t& request, const char* name, Call& call);
    void Show(Look& look, List list);
    // When each was unlocked, from the lines of a file such as SessionText.
    static void ReadUnlocks(const std::string& text, const std::function<void(u32 id, u64 at, bool hardcore)>& each);
    static void Arrange(List& list);

    void LogFrameTimes();

    // The thread that talks to the server, started by the first request.
    static void ThreadEntry(void* arg);
    void Run();
    bool StartWorker();
    void StopWorker();
    void Ask(std::unique_ptr<Call> call);
    void Perform(Http::Client& client, Call& call);
    void Deliver(Call& call);
    void Settle();

    rc_client_t* Client = nullptr;
    bool Enabled = false;
    bool Ending = false;   // nothing new is sent
    bool Stopping = false; // nothing at all

    Account User;
    std::string UserName, Token; // for the server
    bool TokenLogin = false;     // under way
    int LoginCount = 0;          // goes up with each login and logout

    std::vector<Kept> Unsent;
    bool KeptUnderWay = false;    // one of SendKept's
    bool BeginAfterKept = false;  // a game waits for them (Begin)
    u64 KeptAtMS = 0;
    int KeptRetries = 0;
    u32 KeptSent = 0;             // since the player was last told
    Verdict Answer = Verdict::Sent; // to the unlock whose answer rcheevos takes in
    int AnswerStatus = 0;           // of what it takes in
    bool SentAgain = false;       // one of rcheevos's got through after a while without a connection

    std::string LookRom, LookBios7; // LookAt's
    std::shared_ptr<Look> Looking;  // for them
    u64 LookAgainMS = 0; // 0: not waiting
    int LookRetries = 0;

    melonDS::NDS* Console = nullptr;
    std::vector<std::string> Hashes;
    size_t HashIndex = 0;
    bool TryNextHash = false;
    bool NotKnown = false; // none of the hashes
    bool GameReady = false;
    bool PicturesDue = false; // it has just become ready: its pictures, from the main thread
    std::vector<u8> Waiting; // OnStateLoaded's, while the game is not ready
    u32 WaitedFrames = 0;    // since
    bool CardOnly = false;    // the game is being loaded, or was, from the card
    bool NoAnswerYet = false; // a moment ago (AfterKept): the card first
    std::string SetText;      // the server's answer, until the set is known to be good
    std::string SetHash;      // the ROM's hash it was asked for
    std::string SessionText;  // the file's contents, of the running game
    u64 RetryAtMS = 0; // 0: not waiting
    int Retries = 0;
    std::deque<Message> Messages;
    Badges Pictures;
    Indicators Corner;

    // The time the watching takes, for the log.
    u64 FrameTicks = 0, FrameTicksMax = 0, FramesAt = 0;
    u32 Frames = 0;
    u64 Reads = 0; // of the DS's memory
    u32 Moves = 0, Starts = 0; // of the indicators

    Thread Worker = {};
    bool Running = false;
    Http::Canceller Cancel;
    Mutex Lock;
    CondVar Wake;
    bool Quit = false;
    std::deque<std::unique_ptr<Call>> Queue, Done;
    std::shared_ptr<Look> LookDue, LookNow; // for the thread, and what it is at
    std::string UnsentText; // the file's new contents, written by the thread
    bool UnsentDue = false;
    std::map<std::string, std::string> Writes; // other files, by their path; after that one
    // While set, rcheevos and what its callbacks use here belong to the
    // thread: Tick and TakeMessage leave them alone, everything else that
    // needs them waits (Settle). No game is ready then, so Frame has nothing
    // to do. Set by the main thread, cleared by the other.
    std::atomic<bool> TakingIn = false;
    std::unique_ptr<Call> Set; // what it takes in
    int Unlocks = 0; // rcheevos's, between OnServerCall and Deliver
};

}

#endif

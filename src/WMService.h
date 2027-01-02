// From WatermelonDS (https://github.com/SapphireRhodonite/WatermelonDS), GPLv3.
// Brought in by docs/wmservice/import.py; [NX2] marks what is ours.
//
// Local wireless without the wireless hardware: the requests the ARM9 sends
// to the ARM7's half of Nintendo's wireless library (WM) are taken out of the
// IPC FIFO and answered here, and what the games exchange goes to the other
// players' WMService (Platform::MP_WM*). DS mode only, and only in a room
// where everyone has it: in any other case the game's own wireless runs.

#ifndef MELONDS_WMSERVICE_H
#define MELONDS_WMSERVICE_H

#include <memory>
#include "types.h"

namespace melonDS
{
class NDS;

class WMService
{
public:
    explicit WMService(NDS& nds);
    ~WMService();
    WMService(const WMService&) = delete;
    WMService& operator=(const WMService&) = delete;

    void Reset();
    void Poll();
    void PollHost();
    bool CanPollHost() const;
    bool DeferFrameWait(u64 delay);
    void FinishFrameWait();
    void SetFrameDeadline(u64 deadline);
    static u64 ThreadWaitTimeUS();
    static u64 ThreadSinceWaitUS(); // [NX2] since the end of its last wait
    void Capture(u32 word);
    void ClearFIFO();
    bool BlocksARM7() const;
    bool Active() const;

    // [NX2] There is a room for it. NDS polls all the time only then, once a
    // frame otherwise.
    bool InRoom() const { return Room; }

    // [NX2] The game's library is unknown: it was left to the DS's hardware.
    bool Refused() const;

private:
    void StopIfTerminal();
    struct Impl;
    std::unique_ptr<Impl> State;
    bool Room = false; // [NX2]
};
}

#endif

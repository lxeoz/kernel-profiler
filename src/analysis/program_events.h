#pragma once
#include "analysis/frame_blame.h"

#include <string>
#include <vector>

// Events that the user may remember: programs that opened or closed, and the moments marked while playing. Each one
// comes with the slow frame around it, which is a clue and not a proof.
namespace kprof
{
enum class PcEventKind : uint8_t { Marked, Opened, Closed };

struct NearFrame
{
    uint32_t frame = kNoIndex;          // in Graphics::frames
    int64_t t0 = 0, t1 = 0;
    bool slow = false;                  // false if it is only the longest one around
};

struct PcEvent
{
    int64_t time = 0;
    PcEventKind kind = PcEventKind::Marked;
    uint32_t process = kNoIndex;        // the one that opened or closed
    uint32_t openedBy = kNoIndex;       // kNoIndex if it is not known, for example because it had already ended
    NearFrame around;                   // of the game; without a frame if there was none to mention
};
// By time. frames: those of the game, or nullptr if there is none.
std::vector<PcEvent> pcEvents(const Trace& trace, const SequenceBlame* frames);

uint32_t parentOf(const Trace& trace, uint32_t process);                // kNoIndex if it is not known
std::string exitText(uint32_t code);                                    // "normally", "because it crashed (0xC0000005)"
std::string pcEventText(const Trace& trace, const PcEvent& event);      // "updater.exe (512) opened, started by svchost.exe (900)"
std::string nearFrameText(const Trace& trace, const PcEvent& event);    // "a slow frame of 53.5 ms, 400 ms before"; may be empty
}

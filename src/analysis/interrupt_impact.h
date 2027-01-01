#pragma once
#include "analysis/frame_blame.h"

#include <stop_token>

namespace kprof
{
// How much time a routine took from the frames of a program. Only the interrupts that stopped a thread that the frame
// was waiting for count: any other one costs the game nothing, however long it is.
struct InterruptImpact
{
    std::string routine;
    bool isr = false;
    int64_t total = 0;
    uint32_t frames = 0;                    // how many it took time from
    int64_t worst = 0;                      // the most in a single frame
    uint32_t worstFrame = kNoIndex;         // in Graphics::frames
};

struct FrameInterrupts
{
    std::vector<InterruptImpact> routines;  // largest total first
    uint32_t frames = 0;                    // examined
    int64_t time = 0;                       // the sum of their lengths
};

// Of the frames that end inside [t0, t1], without pauses. Empty if thread activity was not recorded or if a stop is
// requested.
FrameInterrupts interruptImpact(const Trace& trace, uint32_t process, int64_t t0, int64_t t1, FrameNamer& namer, std::stop_token stop = {});
// The game or, without one, the program that most looks like it; never the desktop compositor. kNoIndex if there is none.
uint32_t mainPresenter(const Trace& trace);
}

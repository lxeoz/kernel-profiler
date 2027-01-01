#pragma once
#include "base/error.h"
#include "model/trace.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Which of the programs that draw is the game. It is often not the one with the most frames: the desktop, a browser or
// this profiler may draw more.
namespace kprof
{
// By its name, since the capture does not say what a program is for.
enum class ProgramKind : uint8_t { Other, Desktop, Compositor, Profiler };
ProgramKind programKind(std::string_view name);

struct ProgramFrames
{
    uint32_t process = 0;               // index in Trace::processes
    uint32_t frames = 0;
    int64_t gpuBusy = 0;                // the sum of its frames; an upper bound if it was estimated
    ProgramKind kind = ProgramKind::Other;
    // It only draws when something changes, so the time between its frames says nothing about speed.
    bool onDemand = false;
    bool tooFew = false;                // it has too few frames to be a running game

    bool couldBeGame() const { return kind == ProgramKind::Other && !onDemand && !tooFew; }
};

struct ProgramChoice
{
    std::vector<ProgramFrames> programs;        // the most likely game first
    // Null if none of them looks like a game.
    const ProgramFrames* game() const { return programs.empty() || !programs[0].couldBeGame() ? nullptr : &programs[0]; }
};
ProgramChoice choosePrograms(const Trace& trace);

// Whether a program had nothing to draw between two moments: none of its threads worked, or its presenting thread was
// waiting for the user. Always true if thread activity was not recorded. threads: threadsOf the process.
bool wasIdle(const Trace& trace, uint32_t process, std::span<const uint32_t> threads, uint32_t presenter, int64_t t0, int64_t t1);
std::vector<uint32_t> threadsOf(const Trace& trace, uint32_t process);

// A game can have several swap chains: a launcher, a video, overlays or the one from before a resolution change. The
// main one is the long-lived one that gives most work to the GPU: counting only frames would choose a 240 Hz overlay
// over a 60 FPS game. 0 if the program presented nothing.
uint64_t mainSwapChain(const Trace& trace, uint32_t process);

// Whether frames were being recorded, to know why a capture has none. Unknown if the capture does not say how it was
// made, as with one from another tool.
enum class FramesRecorded : uint8_t { Yes, No, Unknown };
FramesRecorded framesRecorded(const Trace& trace);

// "Nothing in this capture looks like a game. These programs drew something: ..." Empty if there is one.
std::string noGameText(const Trace& trace, const ProgramChoice& choice);
// "Also drawing, and not counted here: game.exe (PID 12, 1200 frames)." Another game, or the same one started again.
std::string otherGamesText(const Trace& trace, const ProgramChoice& choice);
// The process with frames that matches a name or a PID; empty = the one that looks like the game.
Result<uint32_t> presentingProcess(const Trace& trace, const std::string& wanted = {});
}

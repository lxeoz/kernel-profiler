#pragma once
#include "analysis/frame_blame.h"
#include "analysis/frame_generation.h"
#include "analysis/frame_path.h"
#include "analysis/frame_stats.h"
#include "analysis/screen_motion.h"

#include <algorithm>
#include <optional>
#include <stop_token>
#include <string>

namespace kprof
{
// Everything that is measured about a game. The reports, the findings and the window start from here.
struct GameStudy
{
    uint32_t process = kNoIndex;        // kNoIndex if there is no game
    std::string noGame;                 // and then, a sentence that says what there is
    std::string notCounted;             // a sentence about other games that also drew; empty if there are none or the caller chose the process
    FrameBlame blame;
    std::vector<FrameSeries> series;    // parallel to FrameBlame::sequences
    size_t main = 0;                    // in both, the swap chain that everything below is about
    FrameStats stats;
    SeenCheck seen;
    MotionCheck motion;
    FrameGeneration generation;
    FramePath path;
    ThreadPlacement placement;          // of FramePath::mainThread

    // A study that was stopped halfway can have fewer series than sequences.
    bool hasFrames() const { return main < std::min(blame.sequences.size(), series.size()) && !frames().sequence.frames.empty() && !series[main].frames.empty(); }
    const SequenceBlame& frames() const { return blame.sequences[main]; }       // only with hasFrames()
};

// process: kNoIndex to look for the game. swapChain: one of its windows, if not the main one. If a stop is requested
// the result is incomplete.
GameStudy studyGame(const Trace& trace, FrameNamer& namer, uint32_t process = kNoIndex, std::stop_token stop = {}, std::optional<uint64_t> swapChain = {},
    const ProgramChoice* programs = nullptr);
// Switches the study to another window of the game without looking for the causes of its slow frames again.
void studyWindow(GameStudy& study, const Trace& trace, FrameNamer& namer, size_t window, std::stop_token stop = {});
}

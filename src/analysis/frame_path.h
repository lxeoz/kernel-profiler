#pragma once
#include "analysis/frame_stats.h"

#include <stop_token>

// What held up the frames of a game, slow or not. frame_blame only looks at the slow ones and at what they had on top of
// the usual, so something that takes a little from every frame never shows there.
namespace kprof
{
struct PathLoss
{
    CauseCategory category = CauseCategory::Unknown;
    uint32_t process = kNoIndex;            // the one responsible
    uint32_t module = 0;                    // only for Interrupt: the driver
    uint32_t thread = kNoIndex;             // of that process, the one that took the most
    Frame routine = 0;                      // only for Interrupt: the one that took the most
    int64_t total = 0;
    int64_t worst = 0;                      // in a single frame
    uint32_t worstFrame = kNoIndex;         // in Graphics::frames
    uint32_t frames = 0;                    // how many it took time from
};

struct FramePath
{
    uint32_t frames = 0;                    // the ones that count in the figures
    int64_t time = 0;                       // the sum of their lengths
    std::vector<PathLoss> losses;           // everything but the work of the game itself, largest first
    // The thread of the game whose work the frames waited for the longest. Often it is not the one that presents.
    uint32_t mainThread = kNoIndex;
    int64_t mainWork = 0;
};
// Empty if a stop is requested.
FramePath followFrames(const Trace& trace, const FrameSeries& series, FrameNamer* namer, std::stop_token stop = {});

// Which CPUs a thread ran on, and whether it had its core for itself.
struct ThreadPlacement
{
    int64_t running = 0;
    uint32_t moves = 0;                     // times that it started to run on another CPU than the last time
    uint32_t cpu = kNoIndex;                // the one where it ran the longest
    int64_t onCpu = 0;                      // how long it ran there

    // A core with two logical CPUs runs two threads at once, each of them slower.
    bool coresKnown = false;                // the capture says which logical CPUs share a core
    int64_t shared = 0;                     // time that it ran while the other logical CPU of its core was busy
    uint32_t sharedWith = kNoIndex;         // the process that was there the longest
    int64_t sharedWithTicks = 0;
    // Instructions per second while sharing the core divided by those while alone. Empty without hardware counters, or if
    // one of the two situations hardly happened.
    std::optional<double> sharedSpeed;
};
// Of the runs that are whole inside [t0, t1].
ThreadPlacement placementOf(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1);
// For each CPU, the other logical CPUs of its core. Empty if it was not recorded.
std::vector<std::vector<uint32_t>> coreSiblings(const Trace& trace);
}

#pragma once
#include "analysis/frame_stats.h"

#include <vector>

// Stretches where the frame rate falls and stays down. None of their frames may count as slow, because each one is like the
// ones around it.
namespace kprof
{
struct PaceDrop
{
    int64_t t0 = 0, t1 = 0;
    double frameMs = 0;                     // the usual frame in it
    FrameStats stats;                       // of its frames
};
struct PaceDrops
{
    double usualMs = 0;                     // the usual frame of the capture
    std::vector<PaceDrop> drops;            // by time
};
// whole: the figures of all the frames. Nothing if the rate varies all the time, if what it dropped to is a limit that somebody
// set, or if the screen was not showing the game.
PaceDrops findPaceDrops(const Trace& trace, const FrameSeries& series, const FrameStats& whole);
}

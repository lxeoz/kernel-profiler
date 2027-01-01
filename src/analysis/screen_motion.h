#pragma once
#include "analysis/frame_stats.h"

#include <cstdint>
#include <vector>

// Whether motion on the screen was even. Each frame draws one moment of the game. If the time between two frames on the
// screen is not the time between their moments, what moves looks jerky, however steady the frame rate is. PresentMon
// calls it animation error.
namespace kprof
{
// Fills FrameFacts::motionError and FrameSeries::momentsMarked, from the rest of the series.
void measureMotion(const Trace& trace, const GameSteps& steps, FrameSeries& series);

struct MotionCheck
{
    bool uneven = false;                // enough to be noticed; if false, do not mention the rest
    double seconds = 0, unevenSeconds = 0;      // seconds compared, and how many of them had many jumps
    size_t frames = 0, jumps = 0;       // in the uneven seconds
    double leastMs = 0;                 // motion error from which a frame is a jump
    double usualMs = 0, worstMs = 0;    // motion error of the jumps
    uint32_t worstFrame = kNoIndex;     // in Graphics::frames
    int64_t worstT0 = 0, worstT1 = 0;   // the second with the most jumps
    std::vector<int64_t> worstTimes;    // start of the seconds with the most jumps, by time
};
MotionCheck checkMotion(const Trace& trace, const FrameSeries& series, const FrameStats& stats);
}

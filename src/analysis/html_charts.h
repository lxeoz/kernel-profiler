#pragma once
#include "analysis/frame_stats.h"

#include <string>
#include <string_view>

// The charts of the HTML report, as SVG. Their colors come from its style sheet, so they work on a light page, on a
// dark one and on paper.
namespace kprof
{
struct FrameMark
{
    int64_t t0 = 0, t1 = 0;
    std::string label;                  // already escaped
    std::string_view cause;             // causeGroupKey
};
// Every frame over time and, on top, the slow ones. Empty without frames.
std::string frameTimeSvg(const Trace& trace, const FrameSeries& series, const FrameStats& stats, const std::vector<FrameMark>& slow);
std::string distributionSvg(const FrameStats& stats);
}

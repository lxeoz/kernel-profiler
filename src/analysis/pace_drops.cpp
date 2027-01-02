#include "analysis/pace_drops.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace kprof
{
namespace
{
constexpr double kWindowMs = 500, kStepMs = 100;    // of the moving window where the usual frame is measured
constexpr double kShortestMs = 500;                 // of a drop
constexpr double kDropped = 0.7;                    // of the usual frame rate. Less than that is seen in any game
constexpr double kLeastGrowthMs = 1;                // at 1,000 FPS, nobody notices a frame that takes half a millisecond more
constexpr size_t kFewestFrames = 8;                 // in a drop
constexpr double kSteady = 0.25, kSteadyShare = 0.6;    // the rate has to be this close to the usual for this much of the time
constexpr double kMostDropped = 0.3;                // of the time: with more, there is no usual rate to drop from
constexpr double kMoreWork = 1.2;
constexpr double kNotShown = 0.9;

double medianOf(std::vector<double>& values)
{
    const auto middle = values.begin() + (ptrdiff_t)(values.size() / 2);
    std::ranges::nth_element(values, middle);
    return *middle;
}

struct Tick
{
    size_t frame = 0;                               // the one in the middle of the window
    double usual = 0;                               // the median of the frames in the window
    size_t piece = 0;
};

// The frames without a gap in between, one piece after the other.
void followPace(const Trace& trace, std::span<const FrameFacts> frames, size_t offset, size_t piece, std::vector<Tick>& ticks)
{
    std::vector<double> ends{ 0 }, inside;
    for (const FrameFacts& frame : frames) ends.push_back(ends.back() + trace.ms(frame.time()));
    size_t first = 0, last = 0, middle = 0;
    for (double time = kWindowMs / 2; time + kWindowMs / 2 <= ends.back(); time += kStepMs)
    {
        while (first + 1 < frames.size() && ends[first + 1] <= time - kWindowMs / 2) ++first;
        while (last < frames.size() && ends[last] < time + kWindowMs / 2) ++last;
        while (middle + 1 < frames.size() && ends[middle + 1] <= time) ++middle;
        inside.clear();
        for (size_t i = first; i < last; ++i) inside.push_back(ends[i + 1] - ends[i]);
        ticks.push_back({ offset + middle, medianOf(inside), piece });
    }
}

// A limit was set for that stretch: a menu, a cutscene or a window in the background. If the refresh of the screen always sets the
// pace, a frame that needs longer also waits for it, so then it has to be the work that did not grow.
bool isOnPurpose(const Trace& trace, std::span<const FrameFacts> frames, const FrameStats& here, const FrameStats& whole)
{
    const auto waits = [](const LimitVerdict& verdict) { return verdict.limit == FrameLimit::Limiter || verdict.limit == FrameLimit::Vsync || verdict.steadyCpu; };
    if (!waits(here.limit)) return false;
    if (here.limit.limit != FrameLimit::Vsync || whole.limit.limit != FrameLimit::Vsync) return true;
    // It asked for every second refresh, for example.
    const auto interval = [&](const FrameFacts& frame) { return trace.graphics.frames[frame.window.frame].syncInterval; };
    if (std::ranges::any_of(frames, [&](const FrameFacts& frame) { return interval(frame) > 1; })) return true;
    const auto grew = [](const Spread& now, const Spread& usual) { return now.count && usual.count && now.median >= kMoreWork * usual.median; };
    return !grew(here.cpu, whole.cpu) && !grew(here.gpu, whole.gpu);
}
}

PaceDrops findPaceDrops(const Trace& trace, const FrameSeries& series, const FrameStats& whole)
{
    PaceDrops found;
    const std::span frames(series.frames);
    std::vector<Tick> ticks;
    for (size_t first = 0, piece = 0; first < frames.size(); ++piece)
    {
        if (!frames[first].counts()) { ++first; continue; }
        size_t end = first + 1;
        while (end < frames.size() && frames[end].counts()) ++end;
        followPace(trace, frames.subspan(first, end - first), first, piece, ticks);
        first = end;
    }
    if (ticks.empty()) return found;
    std::vector<double> rates;
    for (const Tick& tick : ticks) rates.push_back(tick.usual);
    const double usual = found.usualMs = medianOf(rates), limit = std::max(usual / kDropped, usual + kLeastGrowthMs);
    const auto share = [&](auto&& is) { return (double)std::ranges::count_if(ticks, is) / (double)ticks.size(); };
    if (share([&](const Tick& tick) { return std::abs(tick.usual / usual - 1) <= kSteady; }) < kSteadyShare || share([&](const Tick& tick) { return tick.usual >= limit; }) > kMostDropped) return found;

    for (size_t i = 0; i < ticks.size();)
    {
        if (ticks[i].usual < limit) { ++i; continue; }
        size_t end = i + 1;
        while (end < ticks.size() && ticks[end].piece == ticks[i].piece && ticks[end].usual >= limit) ++end;
        // The window only notices it once most of its frames are long, and there are fewer of those in the same time.
        const auto isLong = [&](size_t frame) { return frames[frame].counts() && trace.ms(frames[frame].time()) >= limit; };
        size_t first = ticks[i].frame, last = ticks[end - 1].frame;
        while (first > 0 && isLong(first - 1)) --first;
        while (last + 1 < frames.size() && isLong(last + 1)) ++last;
        i = end;
        while (i < ticks.size() && ticks[i].frame <= last) ++i;

        const auto stretch = frames.subspan(first, last - first + 1);
        PaceDrop drop{ .t0 = stretch.front().window.t0, .t1 = stretch.back().window.t1 };
        if (stretch.size() < kFewestFrames || trace.ms(drop.t1 - drop.t0) < kShortestMs) continue;
        std::vector<double> times;
        int64_t hidden = 0;
        for (const FrameFacts& frame : stretch)
        {
            times.push_back(trace.ms(frame.time()));
            if (trace.graphics.frames[frame.window.frame].dropped) hidden += frame.time();
        }
        drop.frameMs = medianOf(times);
        const double length = (double)(drop.t1 - drop.t0);
        const bool seldomHidden = whole.displayKnown && (double)whole.dropped < kNotShown * (double)whole.displayKnown;
        if (drop.frameMs < limit || (seldomHidden && (double)hidden > kNotShown * length)) continue;
        drop.stats = frameStats(trace, series, drop.t0 + 1, drop.t1);
        if (!isOnPurpose(trace, stretch, drop.stats, whole)) found.drops.push_back(std::move(drop));
    }
    return found;
}
}

#include "analysis/screen_motion.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace kprof
{
namespace
{
struct Moments { int64_t made = 0, presented = 0, shown = 0; };

// Without marks from the game, the moment of a frame is only known to be between the previous Present and its own,
// because a limiter can sleep at either end. The smaller of the two errors is used.
int64_t errorOf(const Moments& before, const Moments& now, bool marked)
{
    const int64_t onScreen = now.shown - before.shown;
    const int64_t made = onScreen - (now.made - before.made), presented = onScreen - (now.presented - before.presented);
    if (marked) return std::abs(made);
    return (made > 0) == (presented > 0) ? std::min(std::abs(made), std::abs(presented)) : 0;
}

// A frame shown one refresh too early or too late has an error of about one refresh. Smaller errors are normal when the
// frame rate is not a divisor of the refresh rate. On fast screens, the limits of the slow frames apply instead.
double leastJump(const FrameStats& stats)
{
    constexpr double kOfTheRefresh = 0.9, kOfTheGap = 0.4, kLeastMs = 4, kSlowScreenHz = 60;
    double hz = stats.refreshHz.value_or(kSlowScreenHz);
    if (stats.mainScreen) hz = std::min(hz, kSlowScreenHz);     // the game may have been on another one
    return std::max({ kOfTheRefresh * 1000 / hz, kOfTheGap * stats.time.median, kLeastMs });
}

struct Second
{
    size_t frames = 0;
    double sum = 0;                     // ms, of its jumps
    std::vector<double> jumps;
    const FrameFacts* worst = nullptr;
};
}

void measureMotion(const Trace& trace, const GameSteps& steps, FrameSeries& series)
{
    series.momentsMarked = std::ranges::any_of(series.frames, [&](const FrameFacts& facts) { return steps.simulationStart(trace.graphics.frames[facts.window.frame]) != 0; });
    std::optional<Moments> before;
    for (FrameFacts& facts : series.frames)
    {
        const GameFrame& frame = trace.graphics.frames[facts.window.frame];
        // With tearing, each part of the screen shows the frame at a different moment.
        if (!facts.counts() || frame.tearing) before.reset();
        if (!facts.counts() || frame.tearing || !frame.shown) continue;
        const Moments now{ series.momentsMarked ? steps.simulationStart(frame) : facts.window.t0, frame.presentStart, frame.shown };
        if (!now.made) continue;
        if (before && now.shown > before->shown) facts.motionError = errorOf(*before, now, series.momentsMarked);
        before = now;
    }
}

MotionCheck checkMotion(const Trace& trace, const FrameSeries& series, const FrameStats& stats)
{
    // kMany: of the frames of a second. In a steady game, at most one in ten has an error of nearly a refresh. A late
    // frame counts twice, because the next one is also closer to it than it should.
    constexpr double kMany = 0.2, kLeastSeconds = 3, kLeastShare = 0.05;
    constexpr size_t kEnoughFrames = 10, kMostTimes = 4;
    MotionCheck check;
    if (series.onDemand) return check;

    std::map<int64_t, Second> seconds;
    check.leastMs = leastJump(stats);
    bool afterSlow = false;
    for (const FrameFacts& facts : series.frames)
    {
        // Slow frames are explained elsewhere, and the error of the next frame is a consequence of them.
        const bool slow = facts.window.verdict == FrameVerdict::Slow, explained = slow || afterSlow;
        afterSlow = slow;
        if (facts.motionError < 0) continue;
        Second& second = seconds[(facts.window.t1 - trace.start) / trace.frequency];
        ++second.frames;
        const double ms = trace.ms(facts.motionError);
        if (ms < check.leastMs || explained) continue;
        second.jumps.push_back(ms);
        second.sum += ms;
        if (!second.worst || facts.motionError > second.worst->motionError) second.worst = &facts;
    }

    std::vector<std::pair<int64_t, const Second*>> uneven;
    std::vector<double> jumps;
    for (const auto& [index, second] : seconds)
    {
        if (second.frames < kEnoughFrames) continue;
        ++check.seconds;
        if ((double)second.jumps.size() < kMany * (double)second.frames) continue;
        uneven.emplace_back(index, &second);
        check.frames += second.frames;
        jumps.append_range(second.jumps);
    }
    check.unevenSeconds = (double)uneven.size();
    check.jumps = jumps.size();
    check.uneven = check.unevenSeconds >= std::max(kLeastSeconds, kLeastShare * check.seconds);
    if (!check.uneven) return check;

    check.usualMs = spreadOf(std::move(jumps)).median;
    std::ranges::stable_sort(uneven, std::greater{}, [](const auto& entry) { return entry.second->sum; });
    const FrameFacts& worst = *uneven.front().second->worst;
    check.worstMs = trace.ms(worst.motionError);
    check.worstFrame = worst.window.frame;
    check.worstT0 = trace.start + uneven.front().first * trace.frequency;
    check.worstT1 = std::min(check.worstT0 + trace.frequency, trace.end);
    for (const auto& [index, second] : uneven) if (check.worstTimes.size() < kMostTimes) check.worstTimes.push_back(trace.start + index * trace.frequency);
    std::ranges::sort(check.worstTimes);
    return check;
}
}

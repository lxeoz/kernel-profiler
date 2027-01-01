#include "analysis/work_change.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace kprof
{
namespace
{
// Work is compared by instructions and never by time, because the same work can take twenty times longer.
constexpr double kNew = 0.1;                // if it used to run less than this share of the instructions, the work is new
constexpr double kSame = 1.25;              // times the usual instructions; up to here it is about the same work
constexpr double kMinGrowth = 1.15;         // times the usual time; smaller differences between frames are chance
constexpr double kMain = 0.6, kPart = 0.25; // of the growth, on a logarithmic scale because the factors multiply
constexpr double kMinMs = 1;                // less is not precise: each end can be wrong by part of a sample

// The most cycles that one miss can cost. The real cost is lower, because out-of-order cores hide part of it. If not even
// this explains kMinShare of the lost cycles, the misses were not the reason.
constexpr double kCacheMissCycles = 400, kBranchMissCycles = 25, kMinShare = 0.3;
constexpr double kMinRise = 1.5;            // times the usual misses

bool explains(const std::optional<double>& before, const std::optional<double>& after, double cycles, double lostPerThousand)
{
    return before && after && *after > kMinRise * *before && (*after - *before) * cycles >= kMinShare * lostPerThousand;
}

std::string rate(double value) { return std::format("{:.{}f}", value, value < 0.995 ? 2 : value < 9.95 ? 1 : 0); }
std::string times(double value) { return value < 9.95 ? std::format("{:.1f} times", value) : std::format("{:.0f} times", value); }

std::string amount(double factor)
{
    return factor > 0.9 && factor < 1.1 ? "about as many as usual" : times(factor) + " as many as usual";
}

std::string workPart(const WorkChange& c)
{
    return std::format("It ran {} instructions instead of the usual {}, {} as many", instructionsText(c.now.instructions),
        instructionsText(c.usual->instructions), times(c.moreWork));
}

std::string speedPart(const WorkChange& c)
{
    return std::format("{:.2f} instructions per cycle instead of {:.2f}", c.now.perCycle, c.usual->perCycle);
}

std::string clockPart(const WorkChange& c)
{
    return std::format("the processor ran at {:.2f} GHz instead of {:.2f} GHz", c.now.ghz, c.usual->ghz);
}

std::string culprits(const WorkChange& c)
{
    std::string text;
    if (c.cacheMisses) text = std::format(" Cache misses went from {} to {} for every 1,000 instructions, which points to waiting for memory.", rate(*c.usual->cacheMisses), rate(*c.now.cacheMisses));
    if (c.branchMisses) text += std::format(" Mispredicted branches went from {} to {} for every 1,000 instructions.", rate(*c.usual->branchMisses), rate(*c.now.branchMisses));
    // If it ran on another kind of CPU, another sentence says so and that is enough explanation.
    if (text.empty() && c.core.kind != CoreChange::Kind::None) return {};
    return text.empty() ? " What slowed it down does not show in the recorded counters. It can be another thread sharing the core, or a different kind of work." : text;
}
}

WorkChange compareWork(const Trace& trace, const CounterTotals& usual, const CounterTotals& now)
{
    WorkChange change;
    const std::optional<WorkFigures> after = figuresOf(trace, now);
    if (!after || now.ticks * 1000 < kMinMs * (double)trace.frequency) return change;
    change.now = *after;
    if (usual.ticks > 0)
    {
        change.usual = figuresOf(trace, usual);
        if (!change.usual) return change;
    }
    if (!change.usual || change.usual->instructions < kNew * after->instructions)
    {
        change.usual.reset();
        change.cause = WorkCause::MoreWork;
        return change;
    }

    const WorkFigures& before = *change.usual;
    change.moreWork = after->instructions / before.instructions;
    change.slowerWork = before.perCycle / after->perCycle;
    change.lowerClock = before.ghz / after->ghz;
    const double growth = std::log(change.moreWork * change.slowerWork * change.lowerClock);
    if (growth < std::log(kMinGrowth)) return change;

    const std::pair<double, WorkCause> parts[] = { { change.moreWork, WorkCause::MoreWork }, { change.slowerWork, WorkCause::SlowerWork }, { change.lowerClock, WorkCause::LowerClock } };
    const auto& main = *std::ranges::max_element(parts, {}, &std::pair<double, WorkCause>::first);
    const bool sameWork = change.moreWork < kSame;
    change.cause = std::log(main.first) >= kMain * growth && (sameWork || main.second == WorkCause::MoreWork) ? main.second : WorkCause::Several;

    if (change.slowerWork > 1)
    {
        const double lost = 1000 / after->perCycle - 1000 / before.perCycle;
        change.cacheMisses = explains(before.cacheMisses, after->cacheMisses, kCacheMissCycles, lost);
        change.branchMisses = explains(before.branchMisses, after->branchMisses, kBranchMissCycles, lost);
    }
    return change;
}

std::string_view workKey(WorkCause cause)
{
    switch (cause)
    {
    case WorkCause::MoreWork:   return "more";
    case WorkCause::SlowerWork: return "slower";
    case WorkCause::LowerClock: return "clock";
    case WorkCause::Several:    return "several";
    case WorkCause::Unknown:    break;
    }
    return "";
}

std::string_view workTitle(WorkCause cause)
{
    switch (cause)
    {
    case WorkCause::MoreWork:   return "More work than usual";
    case WorkCause::SlowerWork: return "The same work, but slower";
    case WorkCause::LowerClock: return "The same work at a lower clock speed";
    case WorkCause::Several:    return "More than one thing at once";
    case WorkCause::Unknown:    break;
    }
    return "";
}

std::string instructionsText(double count)
{
    if (count >= 9.995e8) return std::format("{:.1f} billion", count / 1e9);
    if (count >= 9.95e4) return std::format("{:.1f} million", count / 1e6);
    return std::format("{:.1f} thousand", count / 1e3);
}

std::string workText(const WorkChange& c)
{
    switch (c.cause)
    {
    case WorkCause::MoreWork:
        return c.usual ? workPart(c) + ": it did more work, or waited in a loop."
            : std::format("It ran {} instructions that a normal frame does not: extra work, or waiting in a loop.", instructionsText(c.now.instructions));
    case WorkCause::SlowerWork:
        return std::format("It ran {} instructions, {}, but each took longer: {}.{}", instructionsText(c.now.instructions), amount(c.moreWork), speedPart(c), culprits(c));
    case WorkCause::LowerClock:
        // An efficiency core always has a lower clock, so there is no need for another reason.
        return std::format("It ran {} instructions, {}, but {}.{}", instructionsText(c.now.instructions), amount(c.moreWork), clockPart(c),
            c.core.kind == CoreChange::Kind::SlowerCore ? "" : " The cause can be heat, a power limit or power saving.");
    case WorkCause::Several:
    {
        const double growth = std::log(c.moreWork * c.slowerWork * c.lowerClock);
        auto counts = [&](double factor) { return std::log(factor) >= kPart * growth; };
        std::string text;
        if (counts(c.moreWork)) text = workPart(c) + ".";
        if (counts(c.slowerWork)) text += std::format("{}Each instruction took longer: {}.{}", text.empty() ? "" : " ", speedPart(c), culprits(c));
        if (counts(c.lowerClock)) { std::string clock = clockPart(c); clock[0] = 'T'; text += (text.empty() ? "" : " ") + clock + "."; }
        return text;
    }
    case WorkCause::Unknown: break;
    }
    return {};
}

std::string workText(const Trace& trace, const WorkChange& change)
{
    const std::string where = coreChangeText(trace, change.core), work = workText(change);
    return where.empty() || work.empty() ? where + work : where + " " + work;
}
}

#include "analysis/slow_groups.h"
#include "analysis/rate_test.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>

namespace kprof
{
namespace
{
constexpr double kChance = 0.05;                // of a false alarm, for all the stretches together
constexpr size_t kFewest = 4;                   // moments in a group
constexpr double kDenser = 3;                   // than if they were spread at random: with many, a smaller difference is certain but says nothing
constexpr double kLongest = 0.25;               // of the whole: what takes longer is how the capture is, and not a moment of it

struct Found
{
    size_t first = 0, last = 0;
    double chance = 1;
};

std::optional<Found> clearestGroup(const std::vector<double>& times, double whole, double shortest)
{
    const size_t count = times.size();
    size_t lengths = 0;
    for (double length = shortest; length <= kLongest * whole; length *= 2) ++lengths;
    Found best;
    for (double length = shortest; length <= kLongest * whole; length *= 2)
    {
        const double share = length / whole, others = (double)(count - 1);
        size_t last = 0;
        for (size_t first = 0; first < count; ++first)
        {
            last = std::max(last, first);
            while (last + 1 < count && times[last + 1] - times[first] <= length) ++last;
            const size_t inside = last - first + 1;
            if (inside < kFewest || (double)inside < kDenser * share * (double)count) continue;
            const double chance = (double)(lengths * count) * chanceOfAtLeast((double)(inside - 1), others, share);
            if (chance < best.chance) best = { first, last, chance };
        }
    }
    return best.chance < kChance ? std::optional(best) : std::nullopt;
}
}

std::vector<MomentGroup> groupMoments(std::span<const double> times, double whole, double shortest, size_t most)
{
    std::vector<MomentGroup> groups;
    if (!(whole > 0) || !(shortest > 0)) return groups;
    // What is left is searched again without each group found, as if its time had not passed.
    std::vector<double> left(times.begin(), times.end());
    std::vector<size_t> which(times.size());
    std::iota(which.begin(), which.end(), size_t{ 0 });
    double remaining = whole;
    while (groups.size() < most && left.size() >= kFewest)
    {
        const auto found = clearestGroup(left, remaining, shortest);
        if (!found) break;
        const double length = left[found->last] - left[found->first];
        // Around the hole that another group left, what is together here may not be so in time.
        const size_t first = which[found->first], count = which[found->last] - first + 1;
        if (count == found->last - found->first + 1)
            groups.push_back({ first, count, (double)times.size() * (times[first + count - 1] - times[first]) / whole });
        for (size_t i = found->last + 1; i < left.size(); ++i) left[i] -= length;
        left.erase(left.begin() + (ptrdiff_t)found->first, left.begin() + (ptrdiff_t)found->last + 1);
        which.erase(which.begin() + (ptrdiff_t)found->first, which.begin() + (ptrdiff_t)found->last + 1);
        remaining -= length;
    }
    std::ranges::sort(groups, {}, &MomentGroup::first);
    // A long one can be found in pieces, because only some lengths are tried.
    for (size_t i = 1; i < groups.size();)
    {
        MomentGroup &before = groups[i - 1], &group = groups[i];
        const auto end = [&](const MomentGroup& g) { return times[g.first + g.count - 1]; };
        const double apart = times[group.first] - end(before), together = end(group) - times[before.first];
        if (group.first != before.first + before.count || apart > std::max(end(before) - times[before.first], end(group) - times[group.first]) / 2 || together > kLongest * whole) { ++i; continue; }
        before.count += group.count;
        before.expected = (double)times.size() * together / whole;
        groups.erase(groups.begin() + (ptrdiff_t)i);
    }
    return groups;
}

std::vector<SlowGroup> findSlowGroups(const Trace& trace, const SequenceBlame& blame)
{
    constexpr double kSameHitchMs = 100, kShortestMs = 1000, kLongHitchMs = 500;
    constexpr size_t kMost = 3;
    // The clock only runs during the frames that count, so that a pause does not separate anything or bring anything together.
    struct Hitch { double time = 0; size_t first = 0, count = 0; int64_t end = 0; };
    std::vector<Hitch> hitches;
    double clock = 0;
    size_t slow = 0;
    for (const FrameWindow& frame : blame.sequence.frames)
    {
        if (frame.t1 <= frame.t0 || isLeftOut(frame.verdict)) continue;
        if (slow < blame.slow.size() && blame.slow[slow].window.frame == frame.frame)
        {
            if (hitches.empty() || trace.ms(frame.t0 - hitches.back().end) > kSameHitchMs) hitches.push_back({ .time = clock, .first = slow });
            ++hitches.back().count;
            hitches.back().end = frame.t1;
            ++slow;
        }
        clock += trace.ms(frame.t1 - frame.t0);
    }
    std::vector<double> times;
    for (const Hitch& hitch : hitches) times.push_back(hitch.time);
    std::vector<SlowGroup> groups;
    const double total = (double)blame.slow.size();
    for (const MomentGroup& found : groupMoments(times, clock, kShortestMs, kMost))
    {
        const Hitch &first = hitches[found.first], &last = hitches[found.first + found.count - 1];
        const size_t end = last.first + last.count;
        groups.push_back({ .t0 = blame.slow[first.first].window.t0, .t1 = blame.slow[end - 1].window.t1, .first = first.first, .count = end - first.first,
            .expected = found.expected * total / (double)hitches.size() });
    }
    // One that goes on for this long is a group by itself: nobody sees it as a single jerk. Unless there are slow frames everywhere.
    for (const Hitch& hitch : hitches)
    {
        const SlowGroup group{ .t0 = blame.slow[hitch.first].window.t0, .t1 = hitch.end, .first = hitch.first, .count = hitch.count };
        const double length = trace.ms(group.t1 - group.t0), share = length / clock;
        if (length < kLongHitchMs || hitch.count < kFewest || share > kLongest || (double)hitch.count < kDenser * share * total
            || total * chanceOfAtLeast((double)(hitch.count - 1), total - 1, share) >= kChance) continue;
        if (std::ranges::any_of(groups, [&](const SlowGroup& other) { return other.first <= group.first && group.first < other.first + other.count; })) continue;
        groups.push_back(group);
        groups.back().expected = total * share;
    }
    std::ranges::sort(groups, std::ranges::greater{}, &SlowGroup::count);
    if (groups.size() > kMost) groups.resize(kMost);
    std::ranges::sort(groups, {}, &SlowGroup::first);
    return groups;
}
}

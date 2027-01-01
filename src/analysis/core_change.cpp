#include "analysis/core_change.h"
#include "analysis/cpu_layout.h"
#include "analysis/formatters.h"

#include <algorithm>
#include <format>
#include <map>
#include <numeric>

namespace kprof
{
namespace
{
constexpr double kUsually = 0.8;            // share of its time on one side; with less, it has no usual side
constexpr double kMostly = 0.5;             // share of the stretch on the unusual side
constexpr double kEnoughMs = 1;             // shorter stretches are not examined

struct Side
{
    uint32_t cpu = kNoIndex;
    int64_t ticks = 0;
};

// How the time is spread by a property of the CPUs. CPUs where it is not known form a group of their own.
template <class Of> auto spread(const CpuTimes& times, Of of)
{
    std::map<decltype(of(0)), Side> sides;
    std::map<decltype(of(0)), int64_t> longest;
    for (uint32_t cpu = 0; cpu < times.size(); ++cpu)
    {
        if (times[cpu] <= 0) continue;
        Side& side = sides[of(cpu)];
        side.ticks += times[cpu];
        if (int64_t& most = longest[of(cpu)]; times[cpu] > most) most = times[cpu], side.cpu = cpu;
    }
    return sides;
}

int64_t sum(const CpuTimes& times) { return std::accumulate(times.begin(), times.end(), int64_t{}); }

// away: whether the second side is a disadvantage for a thread that usually runs on the first.
template <class Of, class Away> CoreChange changeOf(const CpuTimes& usual, const CpuTimes& now, Of of, Away away)
{
    const auto before = spread(usual, of), after = spread(now, of);
    const auto home = std::ranges::max_element(before, {}, [](const auto& entry) { return entry.second.ticks; });
    CoreChange change{ .running = sum(now) };
    const int64_t all = sum(usual);
    if (home == before.end() || (double)home->second.ticks < kUsually * (double)all) return {};
    int64_t longest = 0;
    for (const auto& [where, side] : after)
    {
        if (!away(home->first, where)) continue;
        change.there += side.ticks;
        if (side.ticks > longest) longest = side.ticks, change.cpu = side.cpu;
    }
    if (!change.there || (double)change.there < kMostly * (double)change.running) return {};
    change.usualCpu = home->second.cpu;
    change.usualShare = (double)home->second.ticks / (double)all;
    return change;
}

std::string withArticle(const std::string& kind) { return (kind.starts_with('e') ? "an " : "a ") + kind; }
}

CoreHabits::CoreHabits(const Trace& trace) : trace_(trace), anyDifference_(severalCoreKinds(trace) || severalCaches(trace)) {}

const CpuTimes& CoreHabits::usual(uint32_t thread)
{
    auto [entry, isNew] = usual_.try_emplace(thread);
    if (!isNew) return entry->second;
    entry->second.resize(trace_.cpus);
    for (uint32_t index : trace_.schedule.ofThread(thread))
        if (const Run& run = trace_.schedule.runs[index]; run.cpu < trace_.cpus) entry->second[run.cpu] += run.t1 - run.t0;
    return entry->second;
}

CoreChange CoreHabits::compare(uint32_t thread, const CpuTimes& now)
{
    const Processor& processor = trace_.pc.processor;
    if (!anyDifference_ || (double)sum(now) * 1000 < kEnoughMs * (double)trace_.frequency) return {};
    const CpuTimes& usually = usual(thread);
    if (severalCoreKinds(trace_))
    {
        CoreChange change = changeOf(usually, now, [&](uint32_t cpu) { return cpu < processor.kinds.size() ? processor.kinds[cpu] : uint8_t{}; }, [](uint8_t home, uint8_t other) { return other < home; });
        if (change.there) { change.kind = CoreChange::Kind::SlowerCore; return change; }
    }
    if (severalCaches(trace_))
    {
        CoreChange change = changeOf(usually, now, [&](uint32_t cpu) { return cpu < processor.cacheOf.size() ? processor.cacheOf[cpu] : kNoIndex; },
            [](uint32_t home, uint32_t other) { return home != other && home != kNoIndex && other != kNoIndex; });
        if (change.there) { change.kind = CoreChange::Kind::OtherCache; return change; }
    }
    return {};
}

std::string coreChangeText(const Trace& trace, const CoreChange& change)
{
    if (change.kind == CoreChange::Kind::None) return {};
    const std::string there = timeText(trace, change.there), running = timeText(trace, change.running);
    if (change.kind == CoreChange::Kind::SlowerCore)
        return std::format("It ran on {} for {} of its {}, and in this capture it spends {} of its time on {}, which does the same work faster.", withArticle(coreKindText(trace, change.cpu)), there, running,
            shareText(change.usualShare, 1), withArticle(coreKindText(trace, change.usualCpu)));
    return std::format("It ran on CPUs with {} for {} of its {}, and in this capture it spends {} of its time on those with {}. Data that it left in that one takes longer to reach.", cacheName(trace, change.cpu), there, running,
        shareText(change.usualShare, 1), cacheName(trace, change.usualCpu));
}
}

#include "analysis/interrupt_costs.h"
#include "analysis/function_ids.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace kprof
{
namespace
{
constexpr size_t kStopCheckEvery = 4096;       // interrupts between two looks at the stop token

// Nearest-rank percentile, so it is always a duration that was measured.
int64_t percentile(const std::vector<int64_t>& sorted, double p)
{
    size_t rank = (size_t)std::ceil(p * (double)sorted.size());
    return sorted[std::clamp<size_t>(rank, 1, sorted.size()) - 1];
}

void addDistribution(InterruptCost& cost, std::vector<int64_t>& durations, std::vector<int64_t>& starts)
{
    std::ranges::sort(durations);
    cost.median = percentile(durations, 0.5);
    cost.p99 = percentile(durations, 0.99);
    double mean = (double)cost.inclusive / cost.count, squares = 0;
    for (int64_t d : durations) squares += ((double)d - mean) * ((double)d - mean);
    cost.deviation = std::sqrt(squares / cost.count);

    if (starts.size() < 2) return;
    std::ranges::sort(starts);
    for (size_t i = 0; i + 1 < starts.size(); ++i) starts[i] = starts[i + 1] - starts[i];
    starts.pop_back();
    std::ranges::sort(starts);
    // The median, so that a long pause does not hide the real rhythm.
    cost.interval = percentile(starts, 0.5);
}
}

std::vector<InterruptCost> interruptCosts(const Trace& trace, FrameNamer& namer, std::stop_token stop)
{
    constexpr int64_t kLongPerSecond = 10'000;      // 1 s / 100 us

    FunctionIds ids(namer);
    std::vector<InterruptCost> costs;
    std::vector<std::vector<int64_t>> durations, starts;
    std::unordered_map<uint64_t, size_t> slots;     // routine and type -> position in costs
    size_t seen = 0;
    std::array<int64_t, kDurationLimits.size()> limits{};
    for (size_t i = 0; i < limits.size(); ++i) limits[i] = kDurationLimits[i] * trace.frequency / 1'000'000;
    for (const Interrupt& interrupt : trace.interrupts)
    {
        if (seen++ % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        // The same routine can run both as a DPC and as an ISR: each one has its own row.
        uint32_t id = ids(interrupt.routine, false).back();
        auto [slot, added] = slots.try_emplace((uint64_t)id << 1 | (interrupt.isr ? 1 : 0), costs.size());
        if (added)
        {
            costs.push_back({ .routine = std::string(ids.name(id)), .isr = interrupt.isr });
            durations.emplace_back();
            starts.emplace_back();
        }

        InterruptCost& cost = costs[slot->second];
        int64_t duration = interrupt.t1 - interrupt.t0;
        ++cost.count;
        durations[slot->second].push_back(duration);
        starts[slot->second].push_back(interrupt.t0);
        if (cost.countByCpu.size() <= interrupt.cpu) cost.countByCpu.resize(interrupt.cpu + 1);
        ++cost.countByCpu[interrupt.cpu];
        cost.exclusive += duration - interrupt.nested;
        cost.inclusive += duration;
        cost.longest = std::max(cost.longest, duration);
        ++cost.histogram[(size_t)(std::ranges::upper_bound(limits, duration) - limits.begin())];
        if (duration * kLongPerSecond > trace.frequency) ++cost.over100us;
    }
    for (size_t i = 0; i < costs.size(); ++i)
    {
        if (stop.stop_requested()) return {};
        addDistribution(costs[i], durations[i], starts[i]);
    }

    std::ranges::sort(costs, [](const InterruptCost& a, const InterruptCost& b)
    {
        return std::tie(b.exclusive, a.isr, a.routine) < std::tie(a.exclusive, b.isr, b.routine);
    });
    return costs;
}

std::vector<CpuInterruptLoad> interruptsByCpu(const Trace& trace, std::stop_token stop)
{
    std::vector<CpuInterruptLoad> cpus(trace.cpus);
    size_t seen = 0;
    for (const Interrupt& interrupt : trace.interrupts)
    {
        if (seen++ % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        if (cpus.size() <= interrupt.cpu) cpus.resize(interrupt.cpu + 1);
        CpuInterruptLoad& load = cpus[interrupt.cpu];
        (interrupt.isr ? load.isr : load.dpc) += interrupt.t1 - interrupt.t0 - interrupt.nested;
        ++(interrupt.isr ? load.isrCount : load.dpcCount);
    }
    return cpus;
}

std::unordered_set<uint32_t> interruptModules(const Trace& trace)
{
    std::unordered_set<uint32_t> modules;
    for (const Interrupt& interrupt : trace.interrupts)
        if (uint32_t module = frameModule(interrupt.routine); module != kNoModule) modules.insert(module);
    return modules;
}
}

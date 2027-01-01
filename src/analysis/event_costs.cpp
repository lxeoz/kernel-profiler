#include "analysis/event_costs.h"

#include <algorithm>
#include <map>
#include <unordered_map>

namespace kprof
{
std::vector<EventCost> eventCosts(const Trace& trace, std::span<const uint32_t> events, std::span<const uint32_t> samples, FrameNamer& namer, std::stop_token stop)
{
    // Added up by address first: naming is the slow part, and a few addresses repeat a lot.
    constexpr size_t kStopCheckEvery = 65536;
    struct Seen { uint32_t events = 0, cpuSamples = 0; };
    std::unordered_map<Frame, Seen> byAddress;
    size_t step = 0;
    auto stopped = [&] { return ++step % kStopCheckEvery == 0 && stop.stop_requested(); };
    for (uint32_t i : events)
    {
        if (stopped()) return {};
        ++byAddress[trace.counters.samples[i].ip].events;
    }
    for (uint32_t i : samples)
    {
        if (stopped()) return {};
        ++byAddress[trace.samples[i].ip].cpuSamples;
    }

    std::map<std::string, Seen> byName;
    for (const auto& [frame, seen] : byAddress)
    {
        if (stopped()) return {};
        Seen& sum = byName[namer.name(frame)];
        sum.events += seen.events;
        sum.cpuSamples += seen.cpuSamples;
    }
    std::vector<EventCost> costs;
    for (const auto& [name, seen] : byName)
        if (seen.events) costs.push_back({ name, seen.events, seen.cpuSamples });
    std::ranges::stable_sort(costs, std::greater{}, &EventCost::events);
    return costs;
}
}

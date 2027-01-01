#pragma once
#include "model/frame_namer.h"

#include <span>
#include <stop_token>

namespace kprof
{
// Which code causes the events that were sampled (Counters::samples), next to its samples of CPU time.
struct EventCost
{
    std::string name;
    uint32_t events = 0;                    // samples of the counter
    uint32_t cpuSamples = 0;                // samples of the timer, in the function itself
};
// Both lists are indices, into Counters::samples and into Trace::samples. Most events first. If a
// stop is requested it returns early with an empty result.
std::vector<EventCost> eventCosts(const Trace& trace, std::span<const uint32_t> events, std::span<const uint32_t> samples,
    FrameNamer& namer, std::stop_token stop = {});
}

#include "analysis/input_latency.h"

#include <algorithm>
#include <iterator>

namespace kprof
{
InputLatency::InputLatency(const Trace& trace, uint32_t process)
{
    std::ranges::copy_if(trace.input.readings, std::back_inserter(readings_), [&](const InputReading& r) { return r.process == process; });
}

int64_t InputLatency::of(const GameFrame& frame, int64_t since) const
{
    if (!frame.shown) return -1;
    const auto next = std::ranges::upper_bound(readings_, frame.presentStart, {}, &InputReading::seen);
    if (next == readings_.begin()) return -1;
    const InputReading& last = *std::prev(next);
    return last.seen >= since && frame.shown > last.read ? frame.shown - last.read : -1;
}
}

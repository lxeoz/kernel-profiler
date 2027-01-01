#pragma once
#include "model/counters.h"

#include <span>

namespace kprof
{
// Turns raw readings into Counters::cpus. Those of a CPU arrive in time order.
//
// A counter that goes back has wrapped around if the difference makes sense for the time that
// passed. If it does not, or if it advances more than any processor could, another program has
// written to it: that stretch is not counted and the next one starts afresh. A stretch with hardly
// any cycles is not counted either: the CPU was idle or running a virtual machine, whose work the
// processor does not count for the host.
class CounterTimeline
{
public:
    CounterTimeline(const std::vector<std::string>& names, size_t cpus, int64_t frequency);
    // Ignores readings with another number of counters: they come from another session.
    void add(uint32_t cpu, int64_t time, std::span<const uint64_t> reading);
    std::vector<CpuCounters> take() { return std::move(cpus_); }

private:
    size_t counters_;
    int cycles_;                            // index of the one that counts cycles; -1 = none
    double ticksPerSecond_;
    std::vector<CpuCounters> cpus_;
    std::vector<uint64_t> previous_;        // the last raw reading of each CPU
};
}

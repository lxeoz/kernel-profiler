#pragma once
#include "model/trace.h"

#include <string>
#include <unordered_map>
#include <vector>

// Whether a thread ran somewhere other than usual: on a slower kind of core, or away from the cache that holds its data.
namespace kprof
{
struct CoreChange
{
    enum class Kind : uint8_t { None, SlowerCore, OtherCache };
    Kind kind = Kind::None;
    uint32_t cpu = kNoIndex, usualCpu = kNoIndex;       // the CPU of each side where it ran longest
    int64_t running = 0, there = 0;                     // time in the stretch, and how much of it was on the unusual side
    double usualShare = 0;                              // share of its time in the whole capture spent on its usual side
};

using CpuTimes = std::vector<int64_t>;                  // ticks, by CPU

class CoreHabits
{
public:
    explicit CoreHabits(const Trace& trace);
    // now: CPU times of the thread in the stretch being examined. Threads that move between both sides all the time give no result.
    CoreChange compare(uint32_t thread, const CpuTimes& now);

private:
    const CpuTimes& usual(uint32_t thread);
    const Trace& trace_;
    bool anyDifference_ = false;
    std::unordered_map<uint32_t, CpuTimes> usual_;
};

std::string coreChangeText(const Trace& trace, const CoreChange& change);       // whole sentences; empty if there is none
}

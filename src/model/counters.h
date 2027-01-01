#pragma once
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// Hardware counters of the processor: cycles, instructions, cache misses... Times in QPC ticks.
namespace kprof
{
constexpr size_t kMaxCounters = 8;          // at once. Windows allows fewer

// Readings of one CPU, taken at its context switches and samples. Counters belong to the CPU, not to the thread. Since there is
// a reading each time a thread enters or leaves, the difference gives exactly what it did. Any other instant falls between two
// readings, at most one sampling interval apart.
struct CpuCounters
{
    std::vector<int64_t> times;             // strictly increasing
    // One row per reading: the ticks counted so far, followed by each counter. Neither advances while the counters cannot be
    // trusted, so a gap shows as time that was not counted, not as time without work.
    std::vector<uint64_t> totals;
};

// The processor interrupts after every N events of one kind, which tells which code causes them.
struct CounterSample
{
    int64_t time = 0;
    uint32_t thread = 0;                    // index into Trace::threads
    uint32_t cpu = 0;
    uint64_t ip = 0;                        // a Frame. It may be a few instructions after the one that caused the event
};

struct Counters
{
    std::vector<std::string> names;         // as Windows calls them; empty = not recorded
    std::vector<CpuCounters> cpus;
    // CPUs whose counters another program changed while recording. Their readings are left out.
    uint32_t disturbedCpus = 0;

    std::string sampledName;                // empty = nothing was sampled
    uint32_t sampledEvery = 0;              // events per sample; 0 = unknown
    std::vector<CounterSample> samples;     // by time

    bool recorded() const { return !names.empty(); }
    size_t columns() const { return names.size() + 1; }     // of CpuCounters::totals
};

// The index in Counters::names of the counters that the analysis understands; -1 = not recorded.
struct CounterRoles
{
    int cycles = -1, instructions = -1, cacheMisses = -1, branchMisses = -1;
};
// Windows names the same counter differently on different processors.
inline CounterRoles rolesOf(const std::vector<std::string>& names)
{
    auto find = [&](std::initializer_list<std::string_view> known) {
        const auto at = std::ranges::find_first_of(names, known);
        return at == names.end() ? -1 : (int)(at - names.begin());
    };
    return {
        .cycles = find({ "TotalCycles", "UnhaltedCoreCycles", "UnhaltedCoreCyclesFixed" }),
        .instructions = find({ "InstructionRetired", "InstructionsRetired", "InstructionsRetiredFixed" }),
        .cacheMisses = find({ "CacheMisses", "LLCMisses" }),
        .branchMisses = find({ "BranchMispredictions", "BranchMispredictsRetired" }) };
}
}

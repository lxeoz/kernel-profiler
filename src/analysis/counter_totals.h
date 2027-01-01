#pragma once
#include "analysis/lane_index.h"

#include <array>
#include <optional>
#include <stop_token>
#include <vector>

// What the processor did during some stretch of a thread: how much work, and how fast. All of it
// is empty if Counters::recorded() is false.
namespace kprof
{
struct CounterTotals
{
    double ticks = 0;                       // running, without DPCs or ISRs
    double counted = 0;                     // part of ticks for which the counters are known
    std::array<double, kMaxCounters> counts{};      // in the order of Counters::names, during `counted`

    CounterTotals& operator+=(const CounterTotals& other);
    CounterTotals scaled(double factor) const;
};

struct WorkFigures
{
    double instructions = 0, cycles = 0;    // of the whole time, assuming that the uncounted part was like the rest
    double perCycle = 0;                    // instructions per cycle
    double ghz = 0;                         // cycles per second of running: the real clock speed
    // For every 1,000 instructions; empty if not recorded.
    std::optional<double> cacheMisses, branchMisses;
};
// Empty if too little of the time was counted to stand for the rest, as with virtual machines, whose
// work the processor does not count for the host.
std::optional<WorkFigures> figuresOf(const Trace& trace, const CounterTotals& totals);
double perThousand(const CounterTotals& totals, const CounterRoles& roles, size_t counter);     // 0 without instructions

// Gives the totals of any stretch quickly. The trace must outlive it.
class CounterMeter
{
public:
    explicit CounterMeter(const Trace& trace);

    // For a stretch in which a single thread was on that CPU. Ends that are not a context switch are
    // interpolated between the readings around them.
    CounterTotals onCpu(uint32_t cpu, int64_t t0, int64_t t1) const;
    CounterTotals ofThread(uint32_t thread, TickRange range = {}) const;

private:
    // Time in interrupts up to the end of each one.
    struct Interrupts
    {
        std::vector<int64_t> ends, sums;
    };
    double interrupted(uint32_t cpu, int64_t t0, int64_t t1) const;

    const Trace& trace_;
    std::vector<Interrupts> interrupts_;
};

struct CounterUsage
{
    std::vector<CounterTotals> threads;     // parallel to Trace::threads
    std::vector<CounterTotals> cpus;        // of the time each one was busy
};
// cpu: counts only what the threads did on that one; `cpus` always has them all. If a stop is requested, the
// result is incomplete.
CounterUsage counterUsage(const Trace& trace, TickRange range = {}, std::optional<uint32_t> cpu = {}, std::stop_token stop = {});

// The work of a game in a few figures, to compare one capture with another.
struct GameWork
{
    // From its first Present in the range to the last one. The loading before that is not a frame.
    uint64_t frames = 0;
    double instructionsPerFrame = 0;        // all its threads
    WorkFigures total;
};
// Empty without counters or two frames, or if too little was counted.
std::optional<GameWork> gameWork(const Trace& trace, uint32_t process, TickRange range = {});

// The work of the presenting thread in a frame, from the end of the previous Present to its own.
// Parallel to Graphics::frames; empty where it is not known.
std::vector<std::optional<WorkFigures>> frameWork(const Trace& trace, uint32_t process, TickRange range = {}, std::stop_token stop = {});
}

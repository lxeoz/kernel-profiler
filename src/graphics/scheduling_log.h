#pragma once
#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace kprof
{
// The log that the GPU keeps when it schedules its own queues: which context gets and loses each engine, on the clock of the
// GPU. In that mode it is the only direct measure of execution, because the CPU only sees when it submits work and when the
// interrupt of its end arrives.
class SchedulingLog
{
public:
    // Time, in QPC ticks, in which a context had the engine. Without work it still keeps the engine until another one needs it.
    struct Run { uint64_t context = 0; int64_t t0 = 0, t1 = 0; };
    struct EngineRuns
    {
        std::vector<Run> runs;              // in order and without overlaps
        int64_t t0 = 0, t1 = 0;             // the stretch that the log covers
    };
    struct ClockPair { uint64_t cpu = 0, gpu = 0; };                // the same instant on both clocks
    using EngineId = std::pair<uint64_t, uint32_t>;                 // adapter, node

    explicit SchedulingLog(int64_t qpcFrequency) : minBaseline_(uint64_t(qpcFrequency / 100)) {}

    // entries: the bytes exactly as they come in the event.
    void add(EngineId engine, ClockPair first, ClockPair second, std::span<const std::byte> entries);
    // Empty for engines whose clock could not be related to QPC.
    std::map<EngineId, EngineRuns> build();

private:
    struct Entry { uint64_t gpuTime = 0, context = 0; bool begins = false; };

    uint64_t minBaseline_;                  // 10 ms: readings closer than this do not give the GPU frequency accurately
    std::map<EngineId, std::vector<Entry>> entries_;
    std::map<uint64_t, std::vector<ClockPair>> clocks_;             // per adapter
};
}

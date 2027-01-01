#include "analysis/idle_states.h"

#include <algorithm>
#include <format>
#include <map>

namespace kprof
{
namespace
{
// Whether the CPU was already asleep when the thread of `run` woke up.
bool foundAsleep(const Trace& trace, const Run& before, const Run& run)
{
    if (run.wake >= trace.schedule.wakes.size() || before.thread >= trace.threads.size() || trace.threads[before.thread].tid) return false;
    const int64_t woken = trace.schedule.wakes[run.wake].time;
    return woken >= before.t0 && woken <= run.t0;
}
}

std::vector<IdleWakeups> idleWakeups(const Trace& trace)
{
    std::map<uint32_t, std::vector<int64_t>> delays;
    const Schedule& schedule = trace.schedule;
    for (uint32_t cpu = 0; cpu + 1 < schedule.cpuOffsets.size(); ++cpu)
    {
        const auto runs = schedule.ofCpu(cpu);
        for (size_t i = 1; i < runs.size(); ++i)
        {
            if (foundAsleep(trace, runs[i - 1], runs[i])) delays[runs[i - 1].idleState].push_back(runs[i].t0 - schedule.wakes[runs[i].wake].time);
        }
    }
    std::vector<IdleWakeups> result;
    for (auto& [state, times] : delays)
    {
        std::ranges::sort(times);
        result.push_back({ state, times.size(), times[times.size() / 2], times[(times.size() - 1) * 99 / 100], times.back() });
    }
    return result;
}

uint32_t idleStateBefore(const Trace& trace, uint32_t index)
{
    const Schedule& schedule = trace.schedule;
    if (!index || index >= schedule.runs.size()) return 0;
    const Run& before = schedule.runs[index - 1], &run = schedule.runs[index];     // the runs of a CPU are consecutive
    return before.cpu == run.cpu && foundAsleep(trace, before, run) ? before.idleState : 0;
}

std::string idleStateText(uint32_t state) { return state ? std::format("in a deep idle state (number {})", state) : std::string(); }
}

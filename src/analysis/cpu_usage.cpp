#include "analysis/cpu_usage.h"
#include "base/text.h"

#include <algorithm>

namespace kprof
{
double ProcessUsage::sampledRatio(const Trace& trace) const
{
    // Without real CPU time there is nothing to compare with, and if the rate changed there is no way to tell.
    if (running <= 0 || trace.mixedIntervals) return 1;
    return (double)samples.size() * trace.sampleMs() / trace.ms(running);
}

CpuUsage analyzeCpuUsage(const Trace& trace)
{
    CpuUsage usage;
    usage.capacity = (trace.end - trace.start) * trace.cpus;

    std::vector<ProcessUsage> all(trace.processes.size());
    for (uint32_t i = 0; i < all.size(); ++i) all[i].process = i;
    for (uint32_t i = 0; i < trace.threads.size(); ++i)
    {
        ProcessUsage& process = all[trace.threads[i].process];
        process.running += trace.threads[i].running;
        process.threads.push_back(i);
    }
    for (uint32_t i = 0; i < trace.samples.size(); ++i)
    {
        const Sample& sample = trace.samples[i];
        ProcessUsage& process = all[trace.threads[sample.thread].process];
        process.samples.push_back(i);
        usage.samplesWithStack += sample.kernelStack >= 0 || sample.userStack >= 0;
        usage.idleSamplesInInterrupt += sample.inInterrupt && trace.processes[process.process].pid == kIdlePid;
    }

    usage.estimated = std::ranges::all_of(trace.threads, [](const Thread& thread) { return !thread.running; });
    if (usage.estimated)
    {
        // Idle CPUs are not sampled, so the time without samples was idle.
        usage.idle = usage.capacity;
        for (ProcessUsage& process : all)
        {
            if (trace.processes[process.process].pid == kIdlePid) continue;
            process.running = (int64_t)((double)process.samples.size() * trace.sampleMs() / 1000 * (double)trace.frequency);
            usage.idle = std::max<int64_t>(usage.idle - process.running, 0);
        }
    }

    for (ProcessUsage& process : all)
    {
        if (trace.processes[process.process].pid == kIdlePid)
        {
            usage.idle += process.running;
            continue;
        }
        if (!process.running && process.samples.empty()) continue;
        std::ranges::stable_sort(process.threads, std::ranges::greater{}, [&](uint32_t i) { return trace.threads[i].running; });
        usage.processes.push_back(std::move(process));
    }
    std::ranges::stable_sort(usage.processes, std::ranges::greater{}, &ProcessUsage::running);
    return usage;
}

int64_t runningTime(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1)
{
    const auto runs = trace.schedule.ofThread(thread);
    const auto end = [&](uint32_t index) { return trace.schedule.runs[index].t1; };
    int64_t total = 0;
    for (auto run = std::ranges::upper_bound(runs, t0, {}, end); run != runs.end() && trace.schedule.runs[*run].t0 < t1; ++run)
        total += std::min(t1, trace.schedule.runs[*run].t1) - std::max(t0, trace.schedule.runs[*run].t0);
    return total;
}

bool matchesProcess(const Process& process, std::string_view filter)
{
    constexpr std::string_view kExtension = ".exe";
    if (filter.empty()) return false;
    std::string_view name = process.name;
    if (equalsNoCase(name, filter) || std::to_string(process.pid) == filter) return true;
    return name.size() == filter.size() + kExtension.size()
        && equalsNoCase(name.substr(0, filter.size()), filter)
        && equalsNoCase(name.substr(filter.size()), kExtension);
}
}

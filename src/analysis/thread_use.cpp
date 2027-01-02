#include "analysis/thread_use.h"
#include "analysis/cpu_layout.h"
#include "analysis/formatters.h"
#include "analysis/known_software.h"
#include "base/text.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <ranges>

namespace kprof
{
namespace
{
constexpr uint32_t kGroupSize = 64;         // the most CPUs in a processor group

uint64_t everyCpu(const Trace& trace) { return trace.cpus >= kGroupSize ? UINT64_MAX : (uint64_t{ 1 } << trace.cpus) - 1; }

bool oneGroup(const Trace& trace) { return trace.cpus && trace.cpus <= kGroupSize && trace.pc.processor.groups.size() <= 1; }

// Where threads that other code asked for start: pools, the C library and the like.
constexpr std::string_view kStarters[] = { "ntdll.dll", "kernel32.dll", "kernelbase.dll", "ntoskrnl.exe", "ntkrnl*", "wow64*.dll", "ucrtbase*.dll", "msvcrt*.dll", "msvcr*.dll", "msvcp*.dll",
    "vcruntime*.dll", "concrt*.dll", "combase.dll", "ole32.dll", "rpcrt4.dll", "sechost.dll", "shcore.dll", "shlwapi.dll", "clr.dll", "coreclr.dll", "mono*.dll", "libwinpthread*.dll", "pthread*.dll",
    "sdl2.dll", "sdl3.dll" };
}

std::optional<uint64_t> allowedCpus(const Trace& trace, uint32_t thread)
{
    if (thread >= trace.threads.size()) return std::nullopt;
    const Thread& t = trace.threads[thread];
    if (!oneGroup(trace) || !t.affinity || affinityChanged(trace, thread) || t.affinity & ~everyCpu(trace)) return std::nullopt;
    return t.affinity;
}

bool affinityChanged(const Trace& trace, uint32_t thread)
{
    if (thread >= trace.threads.size() || !oneGroup(trace)) return false;
    const Thread& t = trace.threads[thread];
    return t.affinity != t.lastAffinity || t.ranOutsideAffinity;
}

std::string allowedCpusText(const Trace& trace, uint32_t thread)
{
    const auto allowed = allowedCpus(trace, thread);
    if (!allowed) return {};
    if (*allowed == everyCpu(trace)) return "all";
    std::vector<uint32_t> cpus;
    for (uint32_t cpu = 0; cpu < trace.cpus; ++cpu) if (*allowed >> cpu & 1) cpus.push_back(cpu);
    return cpuListText(cpus);
}

uint32_t takerOf(const Trace& trace, uint32_t run)
{
    const Schedule& schedule = trace.schedule;
    if (run >= schedule.runs.size() || run + 1 == schedule.runs.size() || !leftReady(schedule.runs[run].end)) return kNoIndex;
    const Run &left = schedule.runs[run], &next = schedule.runs[run + 1];
    if (next.cpu != left.cpu || next.t0 != left.t1 || next.thread == left.thread) return kNoIndex;
    const auto isReal = [&](uint32_t thread) { return thread < trace.threads.size() && trace.threads[thread].tid != 0 && trace.threads[thread].tid != UINT32_MAX; };
    return isReal(left.thread) && isReal(next.thread) ? run + 1 : kNoIndex;
}

std::optional<int> priorityOf(const Trace& trace, uint32_t run)
{
    if (run >= trace.schedule.runs.size()) return std::nullopt;
    const Run& r = trace.schedule.runs[run];
    // The first run of each CPU has the priority of its exit, so it has none if it never left. Those of isDriverWork say 63,
    // which is not the priority of a thread: nothing can take the CPU from them.
    const bool recorded = r.end != RunEnd::Unknown || run != trace.schedule.cpuOffsets[r.cpu];
    return recorded && r.priority >= 0 && r.priority < 32 ? std::optional((int)r.priority) : std::nullopt;
}

ThreadUse threadUse(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1)
{
    const Schedule& schedule = trace.schedule;
    ThreadUse use{ .thread = thread };
    std::array<int64_t, 32> byPriority{};
    std::map<uint32_t, uint32_t> takers;
    const auto runs = schedule.ofThread(thread);
    auto at = std::ranges::lower_bound(runs, t0, {}, [&](uint32_t i) { return schedule.runs[i].t1; });
    const Run* previous = at == runs.begin() ? nullptr : &schedule.runs[*std::prev(at)];
    for (; at != runs.end(); ++at)
    {
        const Run& run = schedule.runs[*at];
        // As in summarizeThreads: ready since it was woken, or since it left a CPU without having to wait for anything.
        const bool woken = run.wake < schedule.wakes.size();
        if (woken || (previous && leftReady(previous->end)))
        {
            int64_t since = woken ? schedule.wakes[run.wake].time : previous->t1;
            if (previous) since = std::max(since, previous->t1);
            use.ready += std::max<int64_t>(0, std::min(run.t0, t1) - std::max(since, t0));
        }
        if (run.t0 > t1) break;
        previous = &run;
        const int64_t ran = std::max<int64_t>(0, std::min(run.t1, t1) - std::max(run.t0, t0));
        use.running += ran;
        if (const auto priority = priorityOf(trace, *at); priority && ran > 0)
        {
            byPriority[(size_t)*priority] += ran;
            if (!use.priority) use.priority = RealPriority{ run.priority, run.priority, run.priority };
            use.priority->lowest = std::min(use.priority->lowest, run.priority);
            use.priority->highest = std::max(use.priority->highest, run.priority);
        }
        if (run.t1 > t1) break;
        if (run.end != RunEnd::Preempted) continue;
        if (const uint32_t taker = takerOf(trace, *at); taker != kNoIndex) ++use.preempted, ++takers[schedule.runs[taker].thread];
    }
    if (use.priority) use.priority->usual = (int8_t)(std::ranges::max_element(byPriority) - byPriority.begin());
    if (const auto most = std::ranges::max_element(takers, {}, [](const auto& taker) { return taker.second; }); most != takers.end())
        use.taker = most->first, use.takerTimes = most->second;
    return use;
}

std::vector<ThreadUse> threadUses(const Trace& trace, int64_t t0, int64_t t1, std::stop_token stop)
{
    std::vector<ThreadUse> uses;
    uses.reserve(trace.threads.size());
    for (uint32_t i = 0; i < trace.threads.size() && !stop.stop_requested(); ++i) uses.push_back(threadUse(trace, i, t0, t1));
    return uses;
}

std::string startModuleName(const Trace& trace, uint32_t thread)
{
    const uint32_t module = thread < trace.threads.size() ? trace.threads[thread].startModule : kNoIndex;
    if (module >= trace.modules.size()) return {};
    const std::string name = narrow(fileNameOf(trace.modules[module].path));
    return std::ranges::any_of(kStarters, [&, lower = lowerCase(name)](std::string_view starter) { return matchesPattern(lower, starter); }) ? std::string() : name;
}

std::string basePriorityText(const Thread& thread)
{
    if (!thread.basePriority) return {};
    const int first = *thread.basePriority, last = thread.lastBasePriority.value_or(*thread.basePriority);
    return first == last ? std::to_string(first) : std::format("{} → {}", first, last);
}

std::vector<std::string> prioritiesSetText(const Trace& trace, uint32_t thread)
{
    constexpr size_t kMostTold = 3;
    const auto at = [&](int64_t time) { return std::format("{:.4f} s", trace.ms(time - trace.start) / 1000); };
    std::vector<std::string> lines;
    size_t set = 0;
    for (const PriorityChange& change : trace.priorities.changes)
        if (change.thread == thread && change.time >= trace.start && ++set <= kMostTold) lines.push_back(std::format("Base priority {} → {} at {}", change.before, change.now, at(change.time)));
    if (set > kMostTold) lines.push_back(std::format("Set {}: Events lists them", countText(set - kMostTold, "more time", "more times")));
    const auto last = std::ranges::find(trace.priorities.multimedia | std::views::reverse, thread, &MultimediaChange::thread);
    if (last != trace.priorities.multimedia.rend())
        lines.push_back(last->joined ? std::format("Joined MMCSS{} at {}", last->task.empty() ? "" : " as " + last->task, at(last->time)) : "Left MMCSS at " + at(last->time));
    return lines;
}

std::string realPriorityText(const std::optional<RealPriority>& priority)
{
    if (!priority) return {};
    return priority->lowest == priority->highest ? std::to_string(priority->usual) : std::format("{} ({} to {})", priority->usual, priority->lowest, priority->highest);
}
}

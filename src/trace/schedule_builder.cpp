#include "trace/schedule_builder.h"

#include <algorithm>
#include <utility>

namespace kprof
{
namespace
{
constexpr uint32_t kMissing = kNoIndex;     // replaced by the unknown thread at the end

// offsets[k] = first position of group k once the runs are sorted by group.
template <class Group>
std::vector<uint32_t> groupOffsets(std::span<const Run> runs, size_t groups, Group group)
{
    std::vector<uint32_t> offsets(groups + 1);
    for (const Run& run : runs) ++offsets[run.*group + 1];
    for (size_t i = 1; i <= groups; ++i) offsets[i] += offsets[i - 1];
    return offsets;
}

// Fills Wake::interrupt with the innermost interrupt being serviced at each wake that came from one.
void linkInterrupts(std::vector<Wake>& wakes, const std::vector<bool>& fromInterrupt, std::span<const Interrupt> interrupts, size_t cpus)
{
    std::vector<std::vector<uint32_t>> byCpu(cpus), open(cpus);
    for (uint32_t i = 0; i < interrupts.size(); ++i)
        if (interrupts[i].cpu < cpus) byCpu[interrupts[i].cpu].push_back(i);
    for (auto& list : byCpu)
        std::ranges::sort(list, [&](uint32_t a, uint32_t b)
        {
            const Interrupt &x = interrupts[a], &y = interrupts[b];
            return x.t0 != y.t0 ? x.t0 < y.t0 : x.t1 > y.t1;    // the one that contains the other goes first
        });

    std::vector<size_t> next(cpus);
    for (size_t i = 0; i < wakes.size(); ++i)
    {
        if (!fromInterrupt[i]) continue;
        Wake& wake = wakes[i];
        const auto& list = byCpu[wake.cpu];
        auto& stack = open[wake.cpu];
        for (size_t& n = next[wake.cpu]; n < list.size() && interrupts[list[n]].t0 <= wake.time; ++n)
        {
            while (!stack.empty() && interrupts[stack.back()].t1 < interrupts[list[n]].t0) stack.pop_back();
            stack.push_back(list[n]);
        }
        while (!stack.empty() && interrupts[stack.back()].t1 < wake.time) stack.pop_back();
        if (!stack.empty()) wake.interrupt = stack.back();
    }
}
}

ScheduleBuilder::ScheduleBuilder(int64_t begin, std::span<const uint32_t> occupants) : begin_(begin)
{
    for (uint32_t cpu = 0; cpu < occupants.size(); ++cpu)
    {
        Run run;
        run.t0 = begin;
        run.thread = occupants[cpu];
        run.cpu = (uint16_t)cpu;
        current_.push_back(push(run));
    }
}

uint32_t ScheduleBuilder::push(const Run& run)
{
    runs_.push_back(run);
    return (uint32_t)runs_.size() - 1;
}

uint32_t ScheduleBuilder::onSwitch(const ThreadSwitch& change)
{
    if (change.time < begin_)
    {
        Run& first = runs_[current_[change.cpu]];
        first.thread = change.newThread;
        first.priority = change.newPriority;
        return kNoIndex;
    }

    Run* current = &runs_[current_[change.cpu]];
    int64_t time = std::max(change.time, current->t0);
    if (current->thread != change.oldThread)
    {
        missedSwitches_ = true;
        Run missing;
        missing.t0 = current->t0;
        missing.t1 = time;
        missing.thread = kMissing;
        missing.cpu = current->cpu;
        current->t1 = current->t0;
        push(missing);

        Run leaving;
        leaving.t0 = time;
        leaving.thread = change.oldThread;
        leaving.priority = change.oldPriority;
        leaving.cpu = missing.cpu;
        current = &runs_[push(leaving)];
    }
    current->t1 = time;
    current->end = change.oldEnd;
    if (change.oldEnd == RunEnd::Waiting) current->waitReason = change.waitReason;
    current->idleState = change.idleState;
    // Priority is recorded on entry; for a thread already on the CPU only the exit one is known.
    if (current_[change.cpu] < current_.size()) current->priority = change.oldPriority;

    Run entering;
    entering.t0 = time;
    entering.thread = change.newThread;
    entering.cpu = (uint16_t)change.cpu;
    entering.priority = change.newPriority;
    if (change.newThread < pendingWake_.size()) entering.wake = std::exchange(pendingWake_[change.newThread], kNoIndex);
    return current_[change.cpu] = push(entering);
}

uint32_t ScheduleBuilder::onReady(uint32_t cpu, int64_t time, uint32_t thread, bool inDpc)
{
    Wake wake;
    wake.time = time;
    wake.thread = thread;
    // The running thread had nothing to do with it if the kernel itself did the waking.
    if (!inDpc) wake.waker = runningOn(cpu);
    wake.cpu = (uint16_t)cpu;
    wakes_.push_back(wake);
    fromInterrupt_.push_back(inDpc);
    if (thread >= pendingWake_.size()) pendingWake_.resize((size_t)thread + 1, kNoIndex);
    return pendingWake_[thread] = (uint32_t)wakes_.size() - 1;
}

Schedule ScheduleBuilder::finish(int64_t end, uint32_t threads, uint32_t unknownThread, std::span<const Interrupt> interrupts)
{
    for (uint32_t run : current_) runs_[run].t1 = std::max(end, runs_[run].t0);
    for (Run& run : runs_)
        if (run.thread == kMissing) run.thread = unknownThread;

    Schedule schedule;
    linkInterrupts(wakes_, fromInterrupt_, interrupts, current_.size());
    schedule.wakes = std::move(wakes_);

    // The runs of a CPU are already in order: just distribute them.
    schedule.cpuOffsets = groupOffsets(runs_, current_.size(), &Run::cpu);
    std::vector<uint32_t> position(runs_.size()), next = schedule.cpuOffsets;
    schedule.runs.resize(runs_.size());
    for (size_t i = 0; i < runs_.size(); ++i)
    {
        position[i] = next[runs_[i].cpu]++;
        schedule.runs[position[i]] = runs_[i];
    }

    // Runs are walked in the order they were opened, which is almost time order: few threads need sorting.
    schedule.threadOffsets = groupOffsets(runs_, threads, &Run::thread);
    next = schedule.threadOffsets;
    schedule.threadRuns.resize(runs_.size());
    for (size_t i = 0; i < runs_.size(); ++i) schedule.threadRuns[next[runs_[i].thread]++] = position[i];
    auto startOf = [&](uint32_t run) { return schedule.runs[run].t0; };
    for (uint32_t thread = 0; thread < threads; ++thread)
    {
        auto first = schedule.threadRuns.begin();
        std::ranges::subrange own(first + schedule.threadOffsets[thread], first + schedule.threadOffsets[thread + 1]);
        if (!std::ranges::is_sorted(own, {}, startOf)) std::ranges::stable_sort(own, {}, startOf);
    }
    runs_ = {};
    return schedule;
}

void summarizeThreads(const Schedule& schedule, std::vector<Thread>& threads)
{
    for (uint32_t i = 0; i < threads.size(); ++i)
    {
        Thread& thread = threads[i];
        const Run* previous = nullptr;
        for (uint32_t index : schedule.ofThread(i))
        {
            const Run& run = schedule.runs[index];
            thread.running += run.t1 - run.t0;
            if (const uint64_t allowed = thread.affinity | thread.lastAffinity) thread.ranOutsideAffinity |= run.cpu >= 64 || !(allowed >> run.cpu & 1);
            bool stayedReady = previous && leftReady(previous->end);
            if (run.wake != kNoIndex || stayedReady)
            {
                int64_t since = run.wake != kNoIndex ? schedule.wakes[run.wake].time : previous->t1;
                if (previous) since = std::max(since, previous->t1);
                // When a thread migrates, its entry on the new CPU may be logged before its exit from
                // the old one: then there was no wait to measure.
                if (since <= run.t0)
                {
                    int64_t waited = run.t0 - since;
                    ++thread.readyCount;
                    thread.readyTotal += waited;
                    thread.readyMax = std::max(thread.readyMax, waited);
                }
            }
            previous = &run;
        }
    }
}
}

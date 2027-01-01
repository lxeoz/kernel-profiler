#pragma once
#include "model/trace.h"

#include <span>
#include <vector>

namespace kprof
{
struct ThreadSwitch
{
    uint32_t cpu;
    int64_t time;
    uint32_t oldThread, newThread;      // indices into Trace::threads
    int8_t oldPriority, newPriority;
    RunEnd oldEnd;
    uint8_t waitReason;                 // KWAIT_REASON of the thread that leaves
    uint8_t idleState = 0;              // only if the thread that leaves is the idle one
};

// Rebuilds who used each CPU and who woke whom. The switches of a CPU and the ready events
// arrive in time order.
//
// Edges: each CPU starts at `begin` with the thread that occupied it and ends at `end` with the
// last one that got in. Those runs are incomplete: the first has no wake or stack, and the last
// ends in RunEnd::Unknown. A CPU with no switches is a single run.
//
// Lost events: if the thread that leaves is not the one that got in, there is no way to tell how
// much time belongs to each, so all of it goes to the unknown thread. Both keep a zero-length
// run, so that the wake of one and the start of the next wait of the other are not lost.
//
// Wakes: the last one before getting in counts. A thread cannot be readied twice without running
// in between, so a repeated wake reveals a lost switch. A wake may arrive before the thread leaves
// the CPU, if its wait was satisfied while leaving. It still counts: wake.time is then earlier than
// t1 of the previous run, and the thread did not wait, it only queued.
class ScheduleBuilder
{
public:
    // occupants: the thread that occupied each CPU at `begin`.
    ScheduleBuilder(int64_t begin, std::span<const uint32_t> occupants);

    // Returns the run that starts. Before `begin` it only updates the occupant of the CPU and returns
    // kNoIndex.
    uint32_t onSwitch(const ThreadSwitch& change);
    // Returns the wake. `inDpc`: woken by the kernel while servicing an interrupt or a timer, not by
    // the running thread. Do not call it for times before `begin` if some CPU has no data there: a
    // switch on that CPU may have already used the wake.
    uint32_t onReady(uint32_t cpu, int64_t time, uint32_t thread, bool inDpc);

    void setRunStack(uint32_t run, int32_t stack) { runs_[run].stack = stack; }
    void setWakeStack(uint32_t wake, int32_t stack) { wakes_[wake].stack = stack; }

    uint32_t runningOn(uint32_t cpu) const { return runs_[current_[cpu]].thread; }
    bool missedSwitches() const { return missedSwitches_; }

    // `interrupts` must be final: Wake::interrupt holds indices into it.
    Schedule finish(int64_t end, uint32_t threads, uint32_t unknownThread, std::span<const Interrupt> interrupts);

private:
    uint32_t push(const Run& run);

    int64_t begin_;
    bool missedSwitches_ = false;
    std::vector<uint32_t> current_;     // open run of each CPU
    std::vector<Run> runs_;             // in the order they were opened
    std::vector<Wake> wakes_;
    std::vector<bool> fromInterrupt_;   // parallel to wakes_
    std::vector<uint32_t> pendingWake_; // by thread: the wake that will explain its next switch-in
};

// Fills each thread's CPU and ready time from its runs.
void summarizeThreads(const Schedule& schedule, std::vector<Thread>& threads);
}

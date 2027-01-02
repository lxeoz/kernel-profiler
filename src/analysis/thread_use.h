#pragma once
#include "model/trace.h"

#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// What each thread gets of the CPUs: the priority it runs at, the CPUs it may use and which threads take its place.
namespace kprof
{
// The CPUs that the affinity of a thread allows, as bits. nullopt if they are not known: they were not recorded, they changed
// during the recording, or the PC has several processor groups, because the capture does not say which one they belong to.
// CPU Sets, another way of choosing CPUs, are not recorded and are not part of the affinity.
std::optional<uint64_t> allowedCpus(const Trace& trace, uint32_t thread);
bool affinityChanged(const Trace& trace, uint32_t thread);      // known to have changed during the recording, in a PC with a single group
std::string allowedCpusText(const Trace& trace, uint32_t thread);       // "all", "0-8, 10-11"; empty if not known

// The run that got the CPU when the thread of `run` lost it or offered it, as an index into Schedule::runs: the one that comes
// right after it on that CPU. kNoIndex if the thread left to wait, and if the CPU was left idle or what came next is not known.
uint32_t takerOf(const Trace& trace, uint32_t run);

// The priority that a thread entered the CPU with; nullopt if it is not known.
std::optional<int> priorityOf(const Trace& trace, uint32_t run);

// The priorities that a thread really ran at. Windows records them when a thread enters a CPU.
struct RealPriority
{
    int8_t usual = 0;                       // the one with the most time
    int8_t lowest = 0, highest = 0;
};

struct ThreadUse
{
    uint32_t thread = kNoIndex;
    int64_t running = 0;
    int64_t ready = 0;                      // able to run, but without a CPU
    std::optional<RealPriority> priority;   // nullopt if it did not run
    uint32_t preempted = 0;                 // times that another thread took its CPU
    uint32_t taker = kNoIndex;              // the thread that did it most
    uint32_t takerTimes = 0;
};

// One for each thread of the trace, in the same order, for what happened in [t0, t1]. It stops halfway if a stop is requested.
std::vector<ThreadUse> threadUses(const Trace& trace, int64_t t0, int64_t t1, std::stop_token stop = {});
// The same for a single thread.
ThreadUse threadUse(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1);

// Name of the file with the function that a thread starts in, such as "nvwgf2um.dll". Empty if it is not known, or if it is one that
// starts threads for anyone: the name of a pool of threads or of the C library would only mislead.
std::string startModuleName(const Trace& trace, uint32_t thread);

std::string basePriorityText(const Thread& thread);                     // "8", "8 → 10" if it changed; empty if not known
// How its priority was set while recording, a line for each: the first changes of the base one, how many more there were, and the last
// time that it joined or left MMCSS. Empty if nothing was seen, which does not mean that it does not use MMCSS.
std::vector<std::string> prioritiesSetText(const Trace& trace, uint32_t thread);
std::string realPriorityText(const std::optional<RealPriority>& priority);      // "10", "10 (8 to 15)"; empty if not known
}

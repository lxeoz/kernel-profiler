#pragma once
#include "analysis/cpu_usage.h"
#include "analysis/frame_blame.h"

#include <cstdint>
#include <span>
#include <unordered_set>
#include <vector>

// Which modules are worth loading symbols for. Loading them all would mean hundreds of useless downloads.
namespace kprof
{
// For a view of those processes: diagnosisModules and the modules in at least 0.5% of the samples of each process. In
// order of importance and without duplicates.
std::vector<uint32_t> modulesToSymbolize(const Trace& trace, std::span<const ProcessUsage* const> processes);

// The ones needed before looking for the causes of slow frames: the kernel, to recognize its timers, and the modules of
// the DPC and ISR routines.
std::unordered_set<uint32_t> diagnosisModules(const Trace& trace);

// The ones in the stacks where the threads of a process waited. A waiting thread uses no CPU, so samples do not show them.
std::vector<uint32_t> waitingModules(const Trace& trace, const ProcessUsage& process);

// The ones that were running while a slow frame waited, also in other processes.
std::unordered_set<uint32_t> causeModules(const Trace& trace, const FrameBlame& blame);
}

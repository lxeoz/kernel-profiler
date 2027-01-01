#pragma once
#include "model/trace.h"

#include <vector>

// A CPU with nothing to do goes to sleep. The deeper the sleep, the longer it takes to start working again.
namespace kprof
{
// How long threads waited for a CPU that was asleep, by how deep it was. 0 is the lightest state.
struct IdleWakeups
{
    uint32_t state = 0;
    size_t count = 0;
    int64_t median = 0, p99 = 0, worst = 0;
};
std::vector<IdleWakeups> idleWakeups(const Trace& trace);     // by state; empty if there is no thread activity

// The idle state of the CPU when the thread of that run woke up; 0 if it was not asleep or only lightly.
uint32_t idleStateBefore(const Trace& trace, uint32_t run);

// "in a deep idle state (number 2)"; empty for the lightest one, which every pause goes through.
std::string idleStateText(uint32_t state);
}

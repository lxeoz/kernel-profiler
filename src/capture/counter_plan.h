#pragma once
#include "base/error.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Chooses which performance counters of the processor to record, among those that Windows offers.
namespace kprof
{
struct CounterSource
{
    uint32_t id = 0;
    std::string name;                       // as Windows calls it: it depends on the processor
};

struct CounterAvailability
{
    std::vector<CounterSource> sources;     // empty if the PC offers none
    uint32_t atOnce = 0;                    // how many can count at the same time, including the one that the sampling timer takes
};
// Works without administrator rights.
Result<CounterAvailability> queryCounters();

struct CounterRequest
{
    bool wanted = false;
    // What to count besides cycles and instructions; empty = cache misses and mispredicted branches.
    std::vector<std::string> names;
};

struct CounterPlan
{
    std::vector<CounterSource> counted;     // the first two are cycles and instructions
    std::optional<CounterSource> sampled;   // takes a sample every so many events, which tells what code causes them
};
// Fails if a requested name does not exist or if cycles or instructions cannot be counted. The
// message is written to follow "...: ".
Result<CounterPlan> planCounters(const CounterAvailability& available, const std::vector<std::string>& names);
}

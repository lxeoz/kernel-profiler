#pragma once
#include <cstdint>
#include <span>

// Whether stutters repeat at a regular pace, which suggests that a periodic task causes them.
namespace kprof
{
struct Periodicity
{
    int64_t period = 0;                 // 0 = no recognizable rhythm
    double regularity = 0;              // 0 to 1; 1 = all of them follow the rhythm and none is missing
    double jitter = 0;                  // deviation from the ideal rhythm, divided by the period
    uint32_t matched = 0;               // stutters that follow the rhythm
};

// times: in order. tolerance: how far from the real moment each time can be.
Periodicity findPeriod(std::span<const int64_t> times, int64_t tolerance);
}

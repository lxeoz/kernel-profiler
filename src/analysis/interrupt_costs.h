#pragma once
#include "model/frame_namer.h"

#include <array>
#include <stop_token>
#include <unordered_set>

// What each DPC and ISR routine cost over the whole capture.
namespace kprof
{
// Limits between the groups of InterruptCost::histogram, in microseconds.
constexpr std::array<uint32_t, 8> kDurationLimits{ 2, 5, 10, 25, 50, 100, 250, 1000 };

struct InterruptCost
{
    std::string routine;
    bool isr = false;
    uint32_t count = 0;
    uint32_t over100us = 0;
    int64_t exclusive = 0;                  // ticks, without nested interrupts
    int64_t inclusive = 0;
    int64_t longest = 0;
    int64_t median = 0;                     // of the inclusive duration
    int64_t p99 = 0;
    double deviation = 0;
    int64_t interval = 0;                   // median between one start and the next; 0 if there was only one
    std::array<uint32_t, kDurationLimits.size() + 1> histogram{};       // how many lasted less than each limit; the last one, the rest
    std::vector<uint32_t> countByCpu;       // index = logical CPU
};

struct CpuInterruptLoad
{
    int64_t dpc = 0, isr = 0;               // exclusive ticks
    uint32_t dpcCount = 0, isrCount = 0;
};

// If a stop is requested they return early with an empty result.
std::vector<InterruptCost> interruptCosts(const Trace& trace, FrameNamer& namer, std::stop_token stop = {});    // largest exclusive first
std::vector<CpuInterruptLoad> interruptsByCpu(const Trace& trace, std::stop_token stop = {});    // index = logical CPU
std::unordered_set<uint32_t> interruptModules(const Trace& trace);
}

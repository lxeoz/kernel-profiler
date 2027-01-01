#pragma once
#include "model/trace.h"

#include <string_view>

// How much CPU each program used.
namespace kprof
{
// PIDs that Windows always gives to the same things: the idle CPUs and the kernel.
inline constexpr uint32_t kIdlePid = 0;

struct ProcessUsage
{
    uint32_t process = 0;                   // index in Trace::processes
    int64_t running = 0;                    // ticks, exact unless CpuUsage::estimated
    std::vector<uint32_t> samples;          // indices in Trace::samples
    std::vector<uint32_t> threads;          // indices in Trace::threads, most CPU first
    double sampledRatio(const Trace&) const;// sampled CPU / real CPU; low in virtual machines
};

struct CpuUsage
{
    std::vector<ProcessUsage> processes;    // with activity, without Idle, most CPU first
    int64_t capacity = 0;                   // ticks available, adding up all CPUs
    int64_t idle = 0;                       // idle ticks
    size_t samplesWithStack = 0;
    size_t idleSamplesInInterrupt = 0;
    bool estimated = false;                 // context switches were not recorded, so times are estimated from the samples
};

inline constexpr std::string_view kEstimatedUsage = "Context switches were not recorded: CPU times are only estimated from the samples.";

CpuUsage analyzeCpuUsage(const Trace& trace);
// Ticks that a thread ran for in [t0, t1).
int64_t runningTime(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1);

// By name (with or without .exe, case-insensitive) or by PID.
bool matchesProcess(const Process& process, std::string_view filter);
}

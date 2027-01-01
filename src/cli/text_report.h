#pragma once
#include "analysis/cpu_usage.h"
#include "model/frame_namer.h"
#include <cstdio>
#include <span>

namespace kprof::cli
{
void printLosses(const Trace& trace, FILE* out = stdout);        // nothing if the trace is complete
void printOverview(const Trace& trace, const CpuUsage& usage, size_t rows);
// The sum of several processes with the same name (browsers, svchost...).
void printGroup(const Trace& trace, const CpuUsage& usage, std::span<const ProcessUsage* const> processes);
void printInterrupts(const Trace& trace, FrameNamer& namer, size_t rows);
void printProcess(const Trace& trace, const ProcessUsage& process, FrameNamer& namer, size_t rows);
}

#pragma once
#include "analysis/counter_totals.h"
#include "analysis/cpu_usage.h"
#include "model/frame_namer.h"

namespace kprof::cli
{
// What the processor counted, by process and by CPU. Nothing if the trace has no counters.
void printCounters(const Trace& trace, const CpuUsage& usage, const CounterUsage& counted, size_t rows);
// Its threads, and the functions behind the counter that was sampled.
void printProcessCounters(const Trace& trace, const ProcessUsage& process, const CounterUsage& counted, FrameNamer& namer, size_t rows);
// One line about the program that presents frames, to compare one capture with another.
void printGameWork(const Trace& trace, uint32_t process);
}

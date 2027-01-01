#pragma once
#include "analysis/memory_requests.h"
#include "analysis/lane_index.h"
#include "base/error.h"

#include <filesystem>
#include <span>

namespace kprof::cli
{
// The memory of the PC, the speed of its processor and what each program takes up. An empty `processes` means all of them.
void printMemory(const Trace& trace, TickRange range, std::span<const uint32_t> processes, size_t rows);
void printMemoryCosts(const Trace& trace, std::span<const MemoryCost> costs, size_t rows);     // who asked for it
// The same for the game alone, in a few lines of the summary.
void printMemorySummary(const Trace& trace, uint32_t game);
// Every reading of each program. The capture only has one when something changed.
Result<void> writeMemoryCsv(const std::filesystem::path& file, const Trace& trace, TickRange range, std::span<const uint32_t> processes);
}

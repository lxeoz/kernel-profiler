#pragma once
#include "analysis/network_use.h"
#include "base/error.h"

#include <filesystem>
#include <span>

namespace kprof::cli
{
// The programs with most traffic and, of those in `paced`, whether what they received had pauses.
void printNetwork(const Trace& trace, const NetworkScope& scope, std::span<const uint32_t> paced, size_t rows);
// The same in a few lines of the summary: the game and the programs with most traffic.
void printNetworkSummary(const Trace& trace, uint32_t game);
// One row per program and second.
Result<void> writeNetworkCsv(const std::filesystem::path& file, const Trace& trace, const NetworkScope& scope);
}

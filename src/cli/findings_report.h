#pragma once
#include "analysis/findings.h"
#include "base/error.h"
#include <filesystem>

namespace kprof::cli
{
void printFindings(const Findings& findings);
// One row per finding. UTF-8.
Result<void> writeFindingsCsv(const std::filesystem::path& file, const Findings& findings);
}

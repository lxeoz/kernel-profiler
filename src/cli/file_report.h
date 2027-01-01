#pragma once
#include "analysis/file_costs.h"
#include <span>

namespace kprof::cli
{
// What each file cost: how long the disks and the programs took with it. paths: whole paths instead of names.
void printFiles(const Trace& trace, std::span<const FileCost> costs, size_t rows, bool paths);
}

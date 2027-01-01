#pragma once
#include "analysis/profile_diff_text.h"

namespace kprof::cli
{
// remarks: how the programs of the two captures were paired.
void printDiff(const std::string& program, const std::vector<std::string>& remarks, const StackProfile& before, const StackProfile& now, const ProfileDiff& diff, size_t rows);
}

#pragma once
#include "cli/options.h"

namespace kprof::cli
{
Result<void> pack(const Options& options);      // saves a copy of a trace with the names of its functions inside
}

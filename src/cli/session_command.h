#pragma once
#include "cli/options.h"

namespace kprof::cli
{
// All the slow frames of a play session, grouped by cause. Analyzes first the captures that have not been analyzed yet.
Result<void> playSession(const Options& options);
}

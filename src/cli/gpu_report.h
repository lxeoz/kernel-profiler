#pragma once
#include "analysis/lane_index.h"

namespace kprof::cli
{
// A few lines for each graphics card: its clocks, how much it worked and what held it back. Nothing if it was not recorded.
void printGraphicsCards(const Trace& trace, TickRange range);
}

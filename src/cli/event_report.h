#pragma once
#include "analysis/program_events.h"

namespace kprof::cli
{
// What the user marked and which programs opened and closed, next to the slow frames of the game.
void printEvents(const Trace& trace, std::span<const PcEvent> events, size_t rows);
}

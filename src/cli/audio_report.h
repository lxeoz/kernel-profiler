#pragma once
#include "model/trace.h"

namespace kprof::cli
{
// Whether the sound was cut and when, the game first. If there is nothing to report, it says why.
void printAudioSummary(const Trace& trace, uint32_t game);
}

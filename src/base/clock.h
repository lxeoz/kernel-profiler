#pragma once
#include <cstdint>

// The clock of every time in a capture: that of QueryPerformanceCounter.
namespace kprof
{
int64_t currentTicks();
int64_t ticksPerSecond();
}

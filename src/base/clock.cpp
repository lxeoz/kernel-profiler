#include "base/clock.h"

#include <windows.h>

namespace kprof
{
int64_t currentTicks()
{
    LARGE_INTEGER time{};
    QueryPerformanceCounter(&time);
    return time.QuadPart;
}

int64_t ticksPerSecond()
{
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    return frequency.QuadPart;
}
}

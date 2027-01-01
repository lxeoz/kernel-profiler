#pragma once
#include <windows.h>
#include <cstdint>

namespace kprof
{
// A LUID as a single number, which is how a capture identifies a graphics card.
constexpr uint64_t luidNumber(const LUID& luid) { return (uint64_t)(uint32_t)luid.HighPart << 32 | luid.LowPart; }
}

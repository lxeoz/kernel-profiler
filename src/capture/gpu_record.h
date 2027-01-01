#pragma once
#include <cstdint>

// What a recording stores about a graphics card every so often. Neither the temperature nor the fan speed.
namespace kprof
{
struct GpuRecord
{
    uint64_t adapter = 0;           // its LUID, which changes every time Windows starts
    int64_t since = 0;              // QPC of the previous query: the values hold from there on
    uint32_t coreMhz = 0, mostCoreMhz = 0, memoryMhz = 0, mostMemoryMhz = 0;   // 0 = unknown
    uint16_t power = 0;             // tenths of a percent of the nominal power of the card; 0 = unknown
    uint8_t zero[6]{};
};
static_assert(sizeof(GpuRecord) == 40);         // as it is written in the capture
}

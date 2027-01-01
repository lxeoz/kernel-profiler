#pragma once
#include "capture/environment.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace kprof
{
// How the logical CPUs of the PC are organized. Each CPU goes by its number in a recording, which counts one group after another.
struct ProcessorLayout
{
    std::vector<uint32_t> groups;               // number of CPUs in each group, up to 64
    std::vector<std::vector<uint32_t>> cores;   // the CPUs of each core
    std::vector<uint32_t> kinds;                // efficiency class of each CPU: the higher, the faster
    struct Cache
    {
        uint64_t bytes = 0;
        std::vector<uint32_t> cpus;
    };
    std::vector<Cache> caches;                  // last level (L3) only
    std::vector<uint32_t> mhz;                  // nominal speed of each CPU; empty if any is unknown
};

// Reads what GetLogicalProcessorInformationEx writes. Empty if it is inconsistent: wrong CPU numbers are worse than none.
std::optional<ProcessorLayout> readProcessorLayout(std::span<const std::byte> records);
std::optional<ProcessorLayout> queryProcessorLayout();

// Adds the layout as entries. A reader that does not know a key shows it as it is.
void describe(const ProcessorLayout& layout, Environment& environment);
}

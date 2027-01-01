#pragma once
#include "model/graphics.h"
#include "model/system.h"
#include "trace/kernel_events.h"

#include <evntcons.h>
#include <map>
#include <optional>
#include <set>

namespace kprof
{
// What a recording writes about each graphics card, see capture/gpu_record.h. An impossible clock speed is left as unknown.
std::optional<GpuReading> decodeGpuReading(Payload data);

struct AdapterNames
{
    uint64_t adapter = 0;           // what the other kernel events call it
    uint64_t luid = 0;              // what programs call it
};
std::optional<AdapterNames> decodeAdapterNames(Payload data);

// The graphics cards that ran some packet.
std::set<uint64_t> workingAdapters(const Graphics& graphics);

// Collects those events; any other is ignored.
class GpuReadings
{
public:
    void onEvent(const EVENT_RECORD& record);
    // Names the cards as `graphics` does, and adds how busy each one was according to its packets.
    std::vector<GpuReading> take(const Graphics& graphics, int64_t end);
    // LUID -> what the kernel events call that graphics card.
    const std::map<uint64_t, uint64_t>& adapters() const { return adapters_; }

private:
    void match(const Graphics& graphics);
    std::vector<GpuReading> readings_;
    std::map<uint64_t, uint64_t> adapters_;
};
}

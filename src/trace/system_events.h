#pragma once
#include "model/system.h"
#include "trace/kernel_events.h"

#include <evntcons.h>
#include <unordered_map>

namespace kprof
{
struct VideoMemoryEvent
{
    uint64_t bytes;
    uint64_t adapter;
    uint32_t pid;
    bool local;                     // memory of the graphics card itself, not the part of the RAM it can use
};
struct ProcessorNumber
{
    uint16_t group;
    uint8_t number;
};
struct ProcessorLimitEvent
{
    ProcessorNumber processor;
    uint32_t percent;
};
struct ProcessorStateEvent
{
    ProcessorNumber processor;
    bool parked;
    uint32_t firmwarePercent, thermalPercent;
};

struct ProcessMemoryEvent
{
    uint32_t pid;
    uint64_t inRam, own, promised;  // bytes
};
struct ProcessorSpeedEvent
{
    ProcessorNumber processor;
    uint64_t length;                // of the measured period, which ends with the event; in units of 100 ns
    uint32_t percent;
};

std::optional<MemoryReading> decodeMemory(Payload data);
std::optional<VideoMemoryEvent> decodeBudget(Payload data);
std::optional<VideoMemoryEvent> decodeUsage(Payload data);
std::optional<VideoMemoryEvent> decodeDemoted(Payload data);
std::optional<ProcessorNumber> decodeParking(Payload data);
std::optional<ProcessorLimitEvent> decodeLimit(Payload data);
std::optional<ProcessorStateEvent> decodeProcessorState(Payload data);
std::optional<ProcessorSpeedEvent> decodeSpeed(Payload data);
std::vector<ProcessMemoryEvent> decodeProcessMemory(Payload data);     // empty if it is damaged

// Collects those events; any other is ignored. Processes are left as PIDs.
class SystemEvents
{
public:
    void onEvent(const EVENT_RECORD& record);
    void onProcessMemory(Payload data, int64_t time);
    // How many CPUs each group has; call it before the first event. These events give a group and a number in it, while the rest of a
    // capture numbers all the CPUs in a row. Without it only the CPUs of the first group can be told.
    void useGroups(std::vector<uint32_t> sizes) { groups_ = std::move(sizes); }
    SystemState take(int64_t frequency, uint32_t cpus);

private:
    std::optional<uint32_t> cpuOf(ProcessorNumber processor) const;
    void onProcessor(const EVENT_DESCRIPTOR& descriptor, Payload data, int64_t time);
    SystemState state_;
    std::vector<uint32_t> groups_{ 64 };
    struct Speed { int64_t time; uint32_t cpu; ProcessorSpeedEvent event; };
    std::vector<Speed> speeds_;
    std::unordered_map<uint32_t, ProcessMemoryEvent> last_;     // by PID: only changes are kept, and few processes change between readings
};
}

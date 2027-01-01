#pragma once
#include <cstdint>
#include <optional>
#include <vector>

// State of the whole PC over time: memory, processor power and graphics card clocks. Times in QPC ticks, sizes in bytes.
// An empty list means that it was not recorded or that nothing changed.
namespace kprof
{
struct MemoryReading
{
    int64_t time = 0;
    uint64_t available = 0;         // free, or holding copies of files that can be discarded at once
    uint64_t modified = 0;          // must be written to disk before it can be used for anything else
    uint64_t commit = 0;            // promised to programs, in RAM or in the page file
};

// Stored only when it changes, so it is valid until the next one of the same process.
struct ProcessMemoryReading
{
    int64_t time = 0;
    uint32_t process = 0;           // index into Trace::processes
    uint64_t inRam = 0;             // working set
    uint64_t own = 0;               // the part of inRam that is not shared with other processes
    uint64_t promised = 0;          // in RAM or in the page file
};

enum class VideoMemoryKind : uint8_t
{
    Budget,                         // how much Windows lets the process keep in the graphics card
    Used,
    Demoted                         // did not fit and was moved to normal memory
};
struct VideoMemoryReading
{
    int64_t time = 0;
    uint64_t adapter = 0;           // as in GpuEngine
    uint64_t bytes = 0;             // from this moment on
    uint32_t process = 0;           // index into Trace::processes
    VideoMemoryKind kind = VideoMemoryKind::Used;
};

enum class ProcessorEventKind : uint8_t
{
    Parked, Unparked,               // Windows stops giving it work to save power, or uses it again
    FirmwareLimit, ThermalLimit     // it may not run faster than `percent` of its nominal performance
};
struct ProcessorEvent
{
    int64_t time = 0;
    uint32_t cpu = 0;
    ProcessorEventKind kind = ProcessorEventKind::Unparked;
    uint32_t percent = 100;         // only for limits; 100 = no limit
};

// Average speed of a CPU while it was working.
struct ProcessorSpeed
{
    int64_t t0 = 0, t1 = 0;
    uint32_t cpu = 0;
    uint32_t percent = 100;         // of its base speed; more than 100 when it boosts
};

// Valid until the next one of the same card.
struct GpuReading
{
    int64_t time = 0;
    uint64_t adapter = 0;           // as in GpuEngine, or a separate identifier if it could not be matched
    uint32_t coreMhz = 0, mostCoreMhz = 0, memoryMhz = 0, mostMemoryMhz = 0;     // current and highest clock; 0 = unknown
    std::optional<uint16_t> power;  // percent of the rated power of the card, which it can slightly exceed; empty if unknown
    std::optional<uint8_t> use;     // percent of the time until the next reading in which the card was working; empty if unknown
};

struct SystemState
{
    std::vector<MemoryReading> memory;              // all by time
    std::vector<ProcessMemoryReading> processMemory;
    std::vector<VideoMemoryReading> videoMemory;
    std::vector<ProcessorEvent> processors;
    std::vector<ProcessorSpeed> speeds;             // by t0
    std::vector<GpuReading> gpus;
};
}

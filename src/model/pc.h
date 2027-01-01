#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The processor, graphics cards and screens of the PC when it recorded. An empty list means that the capture does not say.
namespace kprof
{
// Lists by CPU use the number that each logical CPU has in the capture. A list is either complete or empty.
struct Processor
{
    std::vector<uint32_t> groups;           // number of CPUs in each processor group of Windows, which holds up to 64
    std::vector<uint8_t> kinds;             // efficiency class. A higher one is faster and uses more power
    struct Cache { uint64_t bytes = 0; };
    std::vector<Cache> caches;              // last level (L3)
    std::vector<uint32_t> cacheOf;          // index into caches; UINT32_MAX = that CPU has none
    std::vector<uint32_t> mhz;              // base speed; 0 = unknown
};

struct GraphicsAdapter
{
    uint64_t luid = 0;                      // identifies it in the programming interfaces of Windows. It changes after every restart
    uint64_t adapter = 0;                   // as in GpuEngine; 0 = unknown
    std::string name, driver;               // the version of the driver; empty = unknown
    std::optional<bool> hardwareScheduling;
};

struct Screen
{
    uint64_t luid = 0;                      // graphics card that it is plugged into
    uint32_t source = 0;                    // video output of that card, as in ScreenOutput
    int32_t x = 0, y = 0;                   // on the desktop; the main one is at 0, 0
    uint32_t width = 0, height = 0, hz = 0;
    uint32_t mostHz = 0;                    // at that resolution; 0 = unknown
};

// On which screen the largest window of a program was at a given moment.
struct WindowPlace
{
    int64_t time = 0;
    uint32_t process = 0;                   // index into Trace::processes
    uint64_t luid = 0;                      // as in Screen
    uint32_t source = 0;
};

struct Pc
{
    Processor processor;
    std::vector<GraphicsAdapter> cards;     // without software adapters
    std::vector<Screen> screens;            // the main one first
    std::vector<WindowPlace> windows;       // by time
};
}

#pragma once
#include "model/trace.h"

#include <optional>
#include <string>
#include <vector>

// What was wrong with the PC as a whole: hardly any memory left, video memory that did not fit, a processor held back or
// a graphics card slower than usual.
namespace kprof
{
enum class SystemTrouble : uint8_t { Memory, VideoMemory, Heat, Firmware, SlowGpu };
struct SystemNote
{
    SystemTrouble trouble = SystemTrouble::Memory;
    std::string text;
};
// In a range, as full sentences. Happening during a slow frame does not prove that they caused it. Empty if nothing was
// wrong or it was not recorded.
std::vector<SystemNote> systemTroubles(const Trace& trace, uint32_t process, int64_t t0, int64_t t1);
std::vector<std::string> systemNotes(const Trace& trace, uint32_t process, int64_t t0, int64_t t1);     // only their texts

// Over the whole capture: when each trouble began and ended. The spans of the same trouble are sorted by time.
struct TroubleSpan
{
    SystemTrouble trouble = SystemTrouble::Memory;
    int64_t t0 = 0, t1 = 0;
};
std::vector<TroubleSpan> troubleSpans(const Trace& trace, uint32_t process);

uint64_t totalMemory(const Trace& trace);       // of the PC, in bytes; 0 = not recorded
uint64_t lowMemory(const Trace& trace);         // with less than this available, Windows starts taking memory from running programs

struct SystemSummary
{
    std::optional<uint64_t> leastAvailable;     // memory, in bytes
    std::optional<uint32_t> mostParked;         // CPUs parked at once
};
SystemSummary summarizeSystem(const Trace& trace);

std::string sizeText(uint64_t bytes);           // "7.9 GB", "412 MB"
}

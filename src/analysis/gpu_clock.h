#pragma once
#include "analysis/system_series.h"

// The clock of each graphics card, and whether it was lower than usual while the card had work. More work and a slower
// card look the same in the time that the packets of a frame take.
namespace kprof
{
struct GpuCard
{
    uint64_t adapter = 0;
    StepSeries core, memory;                    // MHz
    StepSeries use;                             // percent of the time that it was working
    StepSeries power;                           // percent of the power that it is designed for
    uint64_t mostCore = 0;                      // the highest clock it can have, or the highest seen
    std::optional<uint64_t> usual;              // the median clock while busy; empty if it hardly ever was
};
std::vector<GpuCard> gpuCards(const Trace& trace);          // the busiest first
// The card that a program draws with. nullptr if there are several and it is not known.
const GpuCard* cardOf(const Trace& trace, std::span<const GpuCard> cards, uint32_t process);

// A stretch in which the card had work nearly all the time and its clock was clearly below the usual one. Lowering the
// clock with little to do is normal and is not included.
struct SlowGpuSpan
{
    int64_t t0 = 0, t1 = 0;
    uint64_t mhz = 0, usual = 0;
    std::optional<uint16_t> power;              // see GpuReading
};
std::vector<SlowGpuSpan> slowGpuSpans(const Trace& trace, uint32_t process);        // by time
std::string slowGpuText(const SlowGpuSpan& slow);

std::string mhzText(uint64_t mhz);              // "1.94 GHz", "810 MHz"
// For a stretch in which the card needed longer: "The graphics card was not going slower then...". Empty if it was
// slower or it is not known.
std::string sameGpuSpeedText(const Trace& trace, uint32_t process, int64_t t0, int64_t t1);
}

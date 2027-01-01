#pragma once
#include "analysis/system_notes.h"

// Memory, video memory and processor over time, to draw them or to know their value at any moment.
namespace kprof
{
// Values that hold until the next one. The extremes of any stretch come from a tree, so the cost of drawing a pixel
// hardly depends on how many values it covers.
class StepSeries
{
public:
    static constexpr uint64_t kUnknown = UINT64_MAX;            // a step without a value
    struct Step
    {
        int64_t time = 0;
        uint64_t value = 0;
    };
    struct Extremes
    {
        uint64_t least = UINT64_MAX, most = 0;
    };

    StepSeries() = default;
    StepSeries(std::vector<Step> steps, int64_t end);           // steps: sorted by time; the last one holds until end

    bool empty() const { return steps_.empty(); }
    std::span<const Step> steps() const { return steps_; }
    std::optional<uint64_t> at(int64_t time) const;             // empty before the first step and from the end on
    std::optional<Extremes> within(int64_t t0, int64_t t1) const;       // of [t0, t1)
    int64_t changeAfter(int64_t time) const;                    // the time of the next step, the end, or INT64_MAX
    Extremes extremes() const { return steps_.empty() ? Extremes{} : tree_[1]; }

private:
    size_t holding(int64_t time) const;                         // index of the step that holds then; steps_.size() if none does
    std::vector<Step> steps_;                                   // consecutive ones have different values
    std::vector<Extremes> tree_;
    int64_t end_ = 0;
};

StepSeries memoryInUse(const Trace& trace);                     // of the whole PC; empty if its total memory is not known

struct ProgramMemorySeries
{
    StepSeries inRam, own, promised;
};
ProgramMemorySeries programMemory(const Trace& trace, uint32_t process);

struct VideoMemorySeries
{
    uint64_t adapter = 0;
    StepSeries used, budget, movedOut;
};
std::vector<VideoMemorySeries> videoMemory(const Trace& trace, uint32_t process);      // one per card, the most used first

// A stretch in which the same number of CPUs were held back and by the same amount.
struct LimitSpan
{
    int64_t t0 = 0, t1 = 0;
    SystemTrouble reason = SystemTrouble::Firmware;             // of the lowest limit: Heat or Firmware
    uint32_t cpus = 0;
    uint32_t percent = 100;                                     // the lowest limit
};
struct ProcessorSeries
{
    std::vector<StepSeries> cpus;       // the speed of each one, in percent of its normal one
    StepSeries speed;                   // the average of them all
    StepSeries parked;                  // how many
    std::vector<LimitSpan> limits;
};
ProcessorSeries processorSeries(const Trace& trace);
// "4.72 GHz", or "139%" if the normal speed is not known or, in an average, not the same for all the CPUs.
std::string speedText(const Trace& trace, uint64_t percent);
std::string speedText(const Trace& trace, uint32_t cpu, uint64_t percent);
// "from 3.10 GHz to 4.72 GHz": the slowest and the fastest CPU at a moment. Empty if all of them run at the same speed.
std::string speedRangeText(const Trace& trace, const ProcessorSeries& processor, int64_t time);

// The memory of a program between two moments, in bytes.
struct ProgramMemory
{
    uint32_t process = 0;
    uint64_t inRam = 0, own = 0, promised = 0;                  // at the end
    uint64_t mostInRam = 0, mostPromised = 0;
    int64_t grew = 0;                                           // how much `promised` changed
    uint64_t video = 0, mostVideo = 0, mostMovedOut = 0;
};
std::vector<ProgramMemory> memoryByProgram(const Trace& trace, int64_t t0, int64_t t1);        // the largest first
}

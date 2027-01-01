#pragma once
#include "model/trace.h"
#include <array>
#include <string>
#include <string_view>

// What the graphics card was doing for a program, by the engine that did it. Windows does not say what was being drawn.
namespace kprof
{
// Main is the 3D engine. It also does compute work if the card has no engine for it, and the two cannot be told apart,
// so its name must always mention both.
enum class GpuTask : uint8_t { Main, Compute, Copy, Video, Other, Count };
GpuTask gpuTaskOf(std::string_view engine);         // by the name of the engine: "3D", "Copy"...
std::string_view taskName(GpuTask task);            // "Drawing and compute"
std::string_view taskInSentence(GpuTask task);      // "copying memory"

// In ticks. Engines can work at the same time, so the sum can exceed the time that passed. -1 = none in the whole capture.
using GpuTaskTimes = std::array<int64_t, (size_t)GpuTask::Count>;

// When the graphics card was working for a program, or for any of them with kNoIndex.
class GpuActivity
{
public:
    GpuActivity(const Trace& trace, uint32_t process);
    bool known() const { return !any_.empty(); }
    bool estimated() const { return estimated_; }
    int64_t within(int64_t t0, int64_t t1) const { return within(any_, t0, t1); }       // on any engine
    GpuTaskTimes tasksWithin(int64_t t0, int64_t t1) const;

private:
    struct Range { int64_t t0, t1; };
    using Ranges = std::vector<Range>;              // disjoint, by time
    static void add(Ranges& ranges, int64_t t0, int64_t t1);
    static int64_t within(const Ranges& ranges, int64_t t0, int64_t t1);

    Ranges any_;
    std::array<Ranges, (size_t)GpuTask::Count> tasks_;
    bool estimated_ = false;
};

// What took longer in a slow frame: "What grew was copying memory: 18.2 ms instead of 5.1 ms." Empty if nothing did.
// Separate compute work may only be waiting for the drawing, so only what it grew beyond that counts.
std::string grownTasksText(const Trace& trace, const GpuTaskTimes& slow, const GpuTaskTimes& usual, bool atMost);
}

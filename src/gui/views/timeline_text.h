#pragma once
#include "analysis/wake_chain.h"
#include "gui/views/timeline_data.h"

// The texts of the timeline: labels, what goes inside a span and tooltips.
namespace kprof::gui::timeline
{
std::string processName(const Trace& trace, uint32_t process);      // "game.exe"
std::string processTitle(const Trace& trace, uint32_t process);     // "game.exe (1234)"
std::string threadName(const Trace& trace, uint32_t thread);        // its name, or "Thread 1234 (nvwgf2um.dll)"
std::string threadTitle(const Trace& trace, uint32_t thread);       // "RenderThread (1234), game.exe"
std::string_view waitText(uint8_t reason);                          // "a timer"; completes "Waiting for …"
std::string rangeText(const Trace& trace, TimeRange range);          // "2.881000–2.903500 s", for copying
std::string segmentText(const Trace& trace, const ChainSegment& segment, FrameNamer& names, bool ownThread);

// The run before or after another of the same thread; kNoIndex if there is none.
uint32_t previousRun(const Trace& trace, uint32_t run);
uint32_t nextRun(const Trace& trace, uint32_t run);

// ---- Contents of tooltips. Call them inside BeginTooltip.

struct TooltipContext
{
    const Trace& trace;
    FrameNamer& names;
    const SystemLanes& lanes;
};
void describeRun(const TooltipContext& c, uint32_t run);
// A gap of a thread at that time: waiting, or ready without a CPU. next = the run that ends it.
void describeGap(const TooltipContext& c, const LaneInterval& gap, int64_t time);
void describePriorities(const Trace& trace, uint32_t thread);      // what was set while recording, if anything
void describeInterrupt(const TooltipContext& c, uint32_t interrupt);
void describePacket(const TooltipContext& c, uint32_t packet);
void describeIo(const TooltipContext& c, uint32_t io);
void describeBurst(const TooltipContext& c, const TrafficBurst& burst, bool several);
void describeSoundCut(const TooltipContext& c, const AudioGap& gap);
void describePipeline(const TooltipContext& c, const PipelineBuild& build, uint32_t count);     // count: how many share the pixel
void describeMemory(const TooltipContext& c, int64_t time);
void describeProgramMemory(const TooltipContext& c, const ProcessLanes& lanes, int64_t time);
void describeVideoMemory(const TooltipContext& c, uint32_t process, const VideoMemorySeries& card, int64_t time);
void describeProcessor(const TooltipContext& c, int64_t time);
void describeCard(const Trace& trace, const GpuCard& card, int64_t time);
void describeFrame(const TooltipContext& c, const FrameWindow& window, const SlowFrame* explanation);
void describeSegment(const TooltipContext& c, const ChainSegment& segment, bool culprit);
// For several intervals that share a pixel.
enum class Content : uint8_t { Runs, Interrupts, Packets, Operations, Frames };
void describeGroup(const TooltipContext& c, const LaneSpan& span, Content content);
}

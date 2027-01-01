#pragma once
#include "analysis/frame_blame.h"
#include "analysis/gpu_clock.h"
#include "analysis/lane_index.h"
#include "analysis/network_use.h"
#include "analysis/program_events.h"
#include "analysis/system_series.h"
#include "session/document.h"
#include "session/selection.h"

#include <array>
#include <stop_token>

// What the timeline shows, calculated once in the background. Drawing only reads it.
namespace kprof::gui::timeline
{
// The frames of one swap chain.
struct FrameStrip
{
    uint32_t process = 0;
    std::vector<FrameWindow> windows;       // by time; only those whose window is known
    LaneIndex lane;                         // item = position in windows
    std::vector<uint32_t> slow;             // positions in windows
    int64_t typical = 0;                    // median of the whole capture
    int64_t ceiling = 1;                    // top of the scale, chosen so that a long pause does not flatten the other frames
};

// How many frames ended in the range. Uses binary search, so it is fast with any number of frames.
size_t framesIn(const FrameStrip& strip, TimeRange range);

struct FramePlace
{
    uint32_t strip = kNoIndex, position = 0;
};

constexpr size_t kLoadBuckets = 1024;
constexpr uint8_t kNoSlot = 0xFF;

struct SystemLanes
{
    std::vector<LaneIndex> cpus;
    std::vector<std::vector<LaneIndex>> interrupts;     // [cpu][depth]
    std::vector<LaneIndex> engines;
    StepSeries memory, memoryLimit;         // in use in the whole PC, and the amount above which it runs short
    uint64_t totalMemory = 0;
    ProcessorSeries processor;
    LaneIndex limits;                       // item = position in processor.limits
    std::vector<GpuCard> cards;
    LaneIndex disk, faults;                 // item = index in Schedule::io; when several overlap, the first
    LaneIndex cuts;                         // of the sound; item = index in Audio::gaps
    bool sound = false;                     // something was playing; otherwise, having no cuts means nothing
    std::vector<FrameStrip> strips;         // the game first, the desktop last
    std::vector<FramePlace> places;         // parallel to Graphics::frames
    uint32_t mainProcess = kNoIndex;        // what the capture is about, unless another is selected
    std::vector<PcEvent> events;            // the moments marked by the user, and the programs that opened and closed
    std::vector<uint8_t> slots;             // color of each process: 0 = the main one; kNoSlot = "others"
    std::array<float, kLoadBuckets> load{}; // CPU busy along the capture, 0 to 1
};
SystemLanes buildSystemLanes(const AnalysisContext& context, std::stop_token stop);

struct ThreadLane
{
    uint32_t thread = 0;
    LaneIndex lane;
    bool presents = false;
    LaneIndex pipelines;                    // Direct3D 12 pipelines that it created; item = index in Pipelines::builds
};

// Threads that ran: those presenting first, then by CPU time.
struct ProcessLanes
{
    uint32_t process = kNoIndex;
    std::vector<ThreadLane> threads;
    size_t relevant = 0;                    // the others hardly did anything and start folded
    // What it received from the network, and what the other programs did. item = position in these lists.
    std::vector<TrafficBurst> received, othersReceived;
    LaneIndex receivedLane, othersReceivedLane;
    ProgramMemorySeries memory;
    std::vector<VideoMemorySeries> video;
};
ProcessLanes buildProcessLanes(const AnalysisContext& context, uint32_t process, std::stop_token stop);
std::vector<ThreadLane> buildThreadLanes(const AnalysisContext& context, const std::vector<uint32_t>& threads, std::stop_token stop);
}

#pragma once
#include "analysis/cause_group.h"
#include "analysis/frame_generation.h"
#include "analysis/frame_stats.h"
#include "gui/widgets.h"
#include "session/document.h"

#include <array>
#include <memory>

// What the Frames view shows about one program, calculated in the background.
namespace kprof::gui
{
enum class FrameValue : uint8_t { Time, Cpu, Gpu, Latency, Input, Motion, Count };
int64_t valueOf(const FrameFacts& frame, FrameValue value);     // ticks; negative = not known

// A summary of kSize consecutive frames. When zoomed out they all fall on the same pixel and the summary is
// enough, because going through every frame of a long capture on every redraw would take too long.
struct FrameBlock
{
    static constexpr size_t kSize = 16;
    struct Extent { int64_t low = -1, high = -1, last = -1; };      // of the known values; negative = none

    int64_t firstEnd = 0, lastEnd = 0;      // when the first and the last of them were presented
    bool allCount = true;                   // if false, some frame is not counted, and the lines are broken there
    std::array<Extent, (size_t)FrameValue::Count> values;
    std::array<int64_t, (size_t)FrameLimit::Count> limited{};       // ticks, by what limited the frames
};
std::vector<FrameBlock> blocksOf(std::span<const FrameFacts> frames);       // the last frames are left out if they do not fill a block

struct FramesData
{
    FrameSeries series;
    std::vector<FrameBlock> blocks;         // of series.frames, starting at the first one
    std::vector<uint32_t> slow;             // positions in series.frames
    SlowCauses causes;
    CauseTally byCause{};     // how many of the slow ones have each cause
    FrameGeneration generation;
    FrameStats whole;                       // of the whole capture
    double highestFps = 0;                  // the top of the FPS scale, where nearly all of them fit
};
// By its index in Graphics::frames; nullptr if it is not one of them.
const FrameFacts* findFrame(const FrameSeries& series, uint32_t frame);

using SharedFrames = std::shared_ptr<const FramesData>;

// The figures, for showing and for copying. The unknown ones are left out.
std::vector<Fact> mainFigures(const FrameStats& stats);
std::vector<Fact> timeFigures(const FrameStats& stats);
std::vector<Fact> averageFigures(const FrameStats& stats);
std::vector<std::string> screenLines(const Trace& trace, const FrameStats& stats);      // how the frames reached the screen
// All the figures as plain text. scope: which program and which part of the capture they are about.
std::string figuresText(const Trace& trace, const FramesData& data, const FrameStats& stats, std::string_view scope);

inline constexpr const char *kTimesTitle = "How long the frames took", *kAveragesTitle = "Average of each frame", *kScreenTitle = "How they reached the screen";
inline constexpr const char* kNoLatency = "When each frame was seen was not recorded, so there is no latency.";
std::string fpsText(double fps);

SharedFrames framesData(const AnalysisContext& context, uint32_t process, uint64_t swapChain, std::stop_token stop);
}

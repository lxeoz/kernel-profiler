#pragma once
#include "analysis/cause_group.h"
#include "gui/views/timeline_data.h"
#include "gui/views/timeline_paint.h"

// The part above the lanes, which is always visible: a small view of the whole capture, the time scale and the frames.
namespace kprof::gui::timeline
{
// Height of the bar for a duration, within the scale of the strip.
float frameHeight(const FrameStrip& strip, int64_t ticks, float height);

// Both the height and the width of a bar are its time. When several share a pixel the slowest one is
// drawn, so that a stutter never disappears when zooming out. causes: nullptr while they are not known.
void paintFrames(LanePainter& painter, const Trace& trace, const FrameStrip& strip, std::span<const LaneSpan> spans, Band band,
    const SlowCauses* causes, std::optional<uint32_t> selected, std::optional<uint32_t> hovered);     // positions in windows

struct RulerTicks
{
    int64_t first = 0, step = 1;            // ticks; first is the first one on screen or the one before it
    int decimals = 0;
    bool seconds = true;                    // otherwise milliseconds
};
RulerTicks rulerTicks(const Trace& trace, const Viewport& view);
// covered: stretches where a figure would be hidden under something else.
void paintRuler(LanePainter& painter, const Trace& trace, const RulerTicks& ticks, Band band, std::span<const std::pair<float, float>> covered);
void paintGrid(LanePainter& painter, const RulerTicks& ticks, Band band);
// With the precision that makes sense at that zoom.
std::string rulerTime(const Trace& trace, const RulerTicks& ticks, int64_t time);

void paintOverview(ImDrawList* list, ImVec2 at, ImVec2 size, const Trace& trace, const SystemLanes& lanes, const FrameStrip* strip,
    const SlowCauses* causes, const Viewport& view, TimeRange selected);
}

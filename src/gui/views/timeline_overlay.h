#pragma once
#include "gui/views/timeline_paint.h"
#include "gui/views/timeline_rows.h"

// What is drawn over the lanes to connect them: wakes, the path of a frame and time marks.
namespace kprof::gui::timeline
{
// The path of a frame, and which of its segments explain why it was slow.
struct FramePath
{
    const WakeChain* chain = nullptr;
    const SlowFrame* slow = nullptr;        // nullptr if it was not slow or is not known yet
    std::vector<bool> culprits;             // parallel to chain->segments
};
FramePath makePath(const WakeChain* chain, const SlowFrame* slow);

// The path as a single lane: what the frame was waiting for at each moment.
void paintPath(LanePainter& painter, const Trace& trace, const FramePath& path, FrameNamer& names, Band band, uint32_t hovered);
uint32_t segmentAt(const Viewport& view, const FramePath& path, double x);      // kNoIndex if none

// top is the screen position of the first row.
void paintPathOnLanes(LanePainter& painter, const Trace& trace, const RowList& rows, float top, const FramePath& path);
// A line from the thread that did the waking to the run that followed. onCpu = drawn on the CPU lane
// instead of the thread lane.
void paintWake(LanePainter& painter, const Trace& trace, const RowList& rows, float top, uint32_t run, bool onCpu, bool strong);

// Darkens what is outside the selected range.
void paintRange(LanePainter& painter, TimeRange range, Band band);
void paintWindow(LanePainter& painter, const FrameWindow& window, Band band);

// A moment marked by the user has a line through every lane and a flag on the ruler. A program that opened or closed
// only has a notch on the ruler, because there can be dozens and few of them matter.
void paintMarks(LanePainter& painter, std::span<const PcEvent> events, Band band);
void paintFlags(LanePainter& painter, std::span<const PcEvent> events, Band ruler);
// The ones under the pointer, when it is on the ruler.
std::span<const PcEvent> eventsAt(const Viewport& view, std::span<const PcEvent> events, double x);
}

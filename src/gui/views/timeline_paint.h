#pragma once
#include "analysis/lane_index.h"
#include "analysis/system_series.h"
#include "gui/theme.h"
#include "gui/views/timeline_columns.h"

#include <algorithm>
#include <array>
#include <span>
#include <string>

// Painting of one lane. What is wider than a pixel is drawn as it is. Everything smaller is added up
// in columns one pixel wide, as tall as the share of the pixel that was active, so that a zoomed out
// lane looks like a usage graph and not like a solid block.
namespace kprof::gui::timeline
{
struct Band
{
    float y = 0, height = 0;
};

ImU32 mix(ImU32 a, ImU32 b, float share);       // opaque; share = how much of b
ImU32 inkOn(ImU32 background);                  // a text color that is readable on it
inline float spanFontSize() { return px(13); }

// The span under the mouse. If several are within reach, runs are preferred over waits, so that a run
// of one pixel can be pointed at.
const LaneSpan* spanAt(std::span<const LaneSpan> spans, const Viewport& view, double x, double reach);

class LanePainter
{
public:
    void begin(ImDrawList* list, float left, const Viewport& view);
    ImDrawList* list() const { return list_; }
    const Viewport& view() const { return *view_; }
    float left() const { return left_; }
    float right() const { return left_ + (float)view_->width(); }
    float x(int64_t time) const;                // a whole pixel, limited to near the visible area

    // fill(item) gives the color of an active item. label(span) gives its possible texts, longest first;
    // the first one that fits is drawn.
    template <class Fill, class Label> void lane(const VisibleLane& lane, Band band, Fill fill, Label label);
    // A thin lane along the top edge of another. scale = the height of the other one, so that a share of
    // time has the same height in both.
    void strip(const VisibleLane& lane, Band band, float scale, ImU32 color);
    // A value over time, filled from the bottom; top = the value at the upper edge. Where several values share a
    // pixel, the stretch from the lowest to the highest is lighter. What goes over the limit has another color.
    void plot(const StepSeries& values, const StepSeries* limit, uint64_t top, Band band, ImU32 color, ImU32 over);
    void outline(int64_t t0, int64_t t1, Band band, ImU32 color, float thickness);
    void write(std::span<const std::string> texts, float x0, float x1, Band band, ImU32 color);

private:
    void flush(std::span<const Column> columns, Band band);
    // The height of each state: all of it, most of it or a line at the bottom.
    static Band shape(LaneState state, Band band);
    void bar(const LaneSpan& span, Band band, ImU32 color);

    ImDrawList* list_ = nullptr;
    const Viewport* view_ = nullptr;
    float left_ = 0;
    std::vector<Column> room_;                  // for columnsOnScreen()
};

template <class Fill, class Label> void LanePainter::lane(const VisibleLane& lane, Band band, Fill fill, Label label)
{
    flush(columnsOnScreen(lane, *view_, room_), band);
    const float narrowest = spanFontSize() * 1.6f;
    for (const LaneSpan& span : lane.bars)
    {
        const ImU32 color = span.active ? fill(span.item) : palette().waiting;
        bar(span, band, color);
        const float x0 = std::max(x(span.t0), left_), x1 = std::min(x(span.t1), right());
        if (x1 - x0 < narrowest) continue;
        const std::array<std::string, 3> texts = label(span);
        if (span.state == LaneState::Active) write(texts, x0, x1, band, inkOn(color));
        else if (span.state == LaneState::Ready) write(texts, x0, x1, shape(span.state, band), inkOn(palette().ready));
        else write(texts, x0, x1, band, mix(palette().muted, palette().surface, 0.3f));
    }
}
}

#pragma once
#include "analysis/lane_index.h"
#include "gui/views/timeline_viewport.h"

#include <functional>
#include <span>
#include <unordered_map>

// Works out what each lane of the timeline has on screen, ready to be painted. It does no drawing.
namespace kprof::gui::timeline
{
// One pixel of a lane.
struct Column
{
    float active = 0, ready = 0;                // share of the pixel
    float most = 0;                             // share of the item that takes the most, which gives the color
    uint32_t color = 0;
};

struct VisibleLane
{
    // The zoom of `columns`. While the lanes catch up after a zoom, it can differ from the one on screen.
    double ticksPerPixel = 0;
    ColumnRange range;
    std::vector<Column> columns;                // of that range: everything too small to be drawn on its own
    std::vector<LaneSpan> bars;                 // everything else
    uint64_t look = 0;                          // the version of the colors that it has
    bool provisional = false;                   // adapted from another zoom, so it must be calculated again
};

// The color of an item that is active in a span.
using LaneColor = std::function<uint32_t(uint32_t item)>;

// When zoomed out there are hundreds of thousands of spans on screen, and going through them on every frame is
// what costs the most, so their sums are kept. They do not depend on the range, so panning only calculates the
// stretch that comes into view. A change of zoom means calculating everything again. That is spread over several
// frames, and the lanes still waiting use the columns of the previous zoom meanwhile.
class LaneCache
{
public:
    void beginFrame();
    bool catchingUp() const { return behind_; }     // some lanes are still waiting, so another frame is needed
    // look: the version of the colors. When it changes, every color is asked for again.
    const VisibleLane& get(const LaneIndex& index, const Viewport& view, uint64_t look, const LaneColor& color);
    void clear() { lanes_.clear(); }

private:
    struct Entry
    {
        uint64_t asked = 0;                     // frame of the last whole query
        VisibleLane lane;
    };
    struct Request
    {
        const LaneIndex& index;
        const Viewport& view;
        const LaneColor& color;
    };
    void moveTo(const Request& request, VisibleLane& lane, ColumnRange range);
    void fill(const Request& request, VisibleLane& lane, ColumnRange missing);

    std::unordered_map<const LaneIndex*, Entry> lanes_;
    std::vector<LaneSpan> arriving_;
    uint64_t frame_ = 0;
    double spent_ = 0;                          // ms spent on whole lanes in this frame
    bool behind_ = false;
    // The latest `asked` among the lanes left waiting, in this frame and in the previous one. Lanes
    // calculated after it let the others go first; otherwise the last ones would never get their turn
    // during a long zoom.
    uint64_t postponed_ = 0, turn_ = UINT64_MAX;
};

// The columns of a lane at the zoom on screen. `room` holds the result if they have to be converted from another zoom.
std::span<const Column> columnsOnScreen(const VisibleLane& lane, const Viewport& view, std::vector<Column>& room);
}

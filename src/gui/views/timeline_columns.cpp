#include "gui/views/timeline_columns.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace kprof::gui::timeline
{
namespace
{
constexpr double kOwnBar = 2;           // pixels; an interval at least this wide is drawn on its own
constexpr size_t kMostCached = 512;     // lanes; old ones stay in the cache after switching to another process
constexpr double kBudget = 0.8;         // ms per frame to catch up with a new zoom
constexpr double kSimilar = 8;          // ratio of zooms; beyond it the previous columns are of no use
// A lane that is waiting has to cost little: its columns can be up to kWidest pixels wide, and what comes into view has
// kRough times less detail, because it will be calculated again in a few frames.
constexpr double kWidest = 1.5, kRough = 4;

bool ownBar(const LaneSpan& span, double ticksPerPixel)
{
    return span.count == 1 && (double)(span.t1 - span.t0) >= kOwnBar * ticksPerPixel;
}

void add(Column& column, float active, float ready, uint32_t color)
{
    column.active += active;
    column.ready += ready;
    if (active <= column.most && column.color) return;
    column.most = active;
    column.color = color;
}

// Splits a span among the columns [from, to) that it covers.
void add(VisibleLane& lane, const LaneSpan& span, ColumnRange among, int64_t start, uint32_t color)
{
    if (!span.active && !span.ready) return;
    const double scale = 1 / lane.ticksPerPixel, origin = (double)lane.range.first;
    const double x0 = (double)(span.t0 - start) * scale - origin, x1 = std::max((double)(span.t1 - start) * scale - origin, x0);
    const int from = (int)(among.first - lane.range.first), to = (int)(among.last - lane.range.first);
    if (x1 < from || x0 >= to) return;
    const float active = (float)span.active * (float)scale, ready = (float)span.ready * (float)scale;
    // Plain conversions, because without SSE4 std::floor is a function call.
    const int first = x0 > from ? (int)x0 : from, last = x1 < to ? (int)x1 : to - 1;
    if (first == last && x0 >= from && x1 < to) return add(lane.columns[(size_t)first], active, ready, color);
    // The ends of a span do not line up with pixels, so each column gets the part that falls in it.
    for (int i = first; i <= last; ++i)
    {
        const float part = std::max(0.0f, (float)((std::min(x1, i + 1.0) - std::max(x0, (double)i)) / (x1 - x0)));
        add(lane.columns[(size_t)i], active * part, ready * part, color);
    }
}

// Zooms out by two without a query: each new column is the sum of two of the previous ones, and the bars that
// become too narrow are added to them. A column without a pair, at the edges, is dropped.
void halve(VisibleLane& lane, int64_t start, const LaneColor& color)
{
    const ColumnRange old = lane.range;
    lane.range = { (old.first + 1) >> 1, old.last >> 1 };
    lane.range.last = std::max(lane.range.last, lane.range.first);
    const size_t odd = (size_t)(lane.range.first * 2 - old.first), count = (size_t)lane.range.count();
    for (size_t i = 0; i < count; ++i)
    {
        const Column a = lane.columns[odd + i * 2], b = lane.columns[odd + i * 2 + 1], &larger = b.most > a.most ? b : a;
        lane.columns[i] = { (a.active + b.active) / 2, (a.ready + b.ready) / 2, larger.most / 2, larger.color ? larger.color : a.color | b.color };
    }
    lane.columns.resize(count);
    lane.ticksPerPixel *= 2;
    std::erase_if(lane.bars, [&](const LaneSpan& bar) {
        if (ownBar(bar, lane.ticksPerPixel)) return false;
        if (bar.active || bar.ready) add(lane, bar, lane.range, start, color(bar.item));
        return true;
    });
}

// Whether its columns can be adapted to what is on screen.
bool similar(const VisibleLane& lane, const Viewport& view)
{
    if (!lane.range.count()) return false;
    const TimeRange screen = view.visible(), covered = view.times(lane.range, lane.ticksPerPixel);
    const int64_t common = std::min(screen.t1, covered.t1) - std::max(screen.t0, covered.t0);
    return (double)common * kSimilar >= (double)screen.length() && lane.ticksPerPixel < view.ticksPerPixel() * kSimilar;
}
}

void LaneCache::beginFrame()
{
    ++frame_;
    spent_ = 0;
    turn_ = std::exchange(behind_, false) ? postponed_ : UINT64_MAX;
    postponed_ = 0;
}

const VisibleLane& LaneCache::get(const LaneIndex& index, const Viewport& view, uint64_t look, const LaneColor& color)
{
    if (lanes_.size() > kMostCached) lanes_.clear();
    Entry& entry = lanes_[&index];
    VisibleLane& lane = entry.lane;
    const Request request{ index, view, color };
    const double ticksPerPixel = view.ticksPerPixel();
    if (std::exchange(lane.look, look) != look) lane.range = {};
    if (lane.range.count() && !lane.provisional && lane.ticksPerPixel == ticksPerPixel)
    {
        moveTo(request, lane, view.columns(ticksPerPixel));
        return lane;
    }
    if (spent_ > kBudget || entry.asked > turn_)
    {
        behind_ = lane.provisional = true;
        postponed_ = std::max(postponed_, entry.asked);
        if (!similar(lane, view))
        {
            lane.ticksPerPixel = ticksPerPixel;
            lane.range = {};
        }
        while (lane.ticksPerPixel * 2 <= ticksPerPixel * kWidest) halve(lane, view.whole().t0, color);
        moveTo(request, lane, view.columns(lane.ticksPerPixel));
        return lane;
    }
    const auto start = std::chrono::steady_clock::now();
    entry.asked = frame_;
    lane.provisional = false;
    lane.ticksPerPixel = ticksPerPixel;
    lane.range = {};
    moveTo(request, lane, view.columns(ticksPerPixel));
    spent_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return lane;
}

void LaneCache::moveTo(const Request& request, VisibleLane& lane, ColumnRange range)
{
    if (lane.range == range) return;
    const ColumnRange old = std::exchange(lane.range, range);
    const ColumnRange kept{ std::max(old.first, range.first), std::min(old.last, range.last) };
    std::vector<Column>& columns = lane.columns;
    if (kept.count() <= 0)
    {
        columns.assign((size_t)range.count(), {});
        lane.bars.clear();
        fill(request, lane, range);
        return;
    }
    columns.erase(columns.begin() + (kept.last - old.first), columns.end());
    columns.erase(columns.begin(), columns.begin() + (kept.first - old.first));
    columns.insert(columns.begin(), (size_t)(kept.first - range.first), {});
    columns.resize((size_t)range.count());
    if (range.first < kept.first) fill(request, lane, { range.first, kept.first });
    if (kept.last < range.last) fill(request, lane, { kept.last, range.last });

    const TimeRange visible = request.view.times(range, lane.ticksPerPixel);
    std::vector<LaneSpan>& bars = lane.bars;
    bars.erase(std::ranges::lower_bound(bars, visible.t1, {}, &LaneSpan::t0), bars.end());
    bars.erase(bars.begin(), std::ranges::upper_bound(bars, visible.t0, {}, &LaneSpan::t1));
}

void LaneCache::fill(const Request& request, VisibleLane& lane, ColumnRange missing)
{
    // One more tick on each side, because the limits are rounded.
    const TimeRange range = request.view.times(missing, lane.ticksPerPixel);
    request.index.query({ range.t0 - 1, range.t1 + 1 }, lane.ticksPerPixel * (lane.provisional ? kRough : 1), arriving_);
    auto keep = arriving_.begin();
    for (const LaneSpan& span : arriving_)
        if (ownBar(span, lane.ticksPerPixel)) *keep++ = span;
        else if (span.active || span.ready) add(lane, span, missing, request.view.whole().t0, request.color(span.item));
    arriving_.erase(keep, arriving_.end());
    // The bars that cross the old edge are already in the list.
    std::vector<LaneSpan>& bars = lane.bars;
    const bool before = !bars.empty() && missing.first == lane.range.first;
    if (before) bars.insert(bars.begin(), arriving_.begin(), std::ranges::lower_bound(arriving_, bars.front().first, {}, &LaneSpan::first));
    else bars.insert(bars.end(), bars.empty() ? arriving_.begin() : std::ranges::upper_bound(arriving_, bars.back().first, {}, &LaneSpan::first), arriving_.end());
}

std::span<const Column> columnsOnScreen(const VisibleLane& lane, const Viewport& view, std::vector<Column>& room)
{
    if (lane.ticksPerPixel == view.ticksPerPixel()) return lane.columns;
    const int width = view.width();
    room.assign((size_t)width, {});
    const double ratio = lane.ticksPerPixel / view.ticksPerPixel();
    const double start = (double)lane.range.first * ratio - (double)view.columns(view.ticksPerPixel()).first;
    for (size_t i = 0; i < lane.columns.size(); ++i)
    {
        const Column& from = lane.columns[i];
        const double x0 = start + (double)i * ratio, x1 = x0 + ratio;
        if ((from.active <= 0 && from.ready <= 0) || x1 <= 0) continue;
        if (x0 >= width) break;
        const int first = x0 > 0 ? (int)x0 : 0, last = std::min((int)x1, width - 1);
        for (int pixel = first; pixel <= last; ++pixel)
        {
            const float part = (float)(std::min(x1, pixel + 1.0) - std::max(x0, (double)pixel));
            add(room[(size_t)pixel], from.active * part, from.ready * part, from.color);
        }
    }
    return room;
}
}

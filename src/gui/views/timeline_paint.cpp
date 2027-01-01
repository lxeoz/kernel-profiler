#include "gui/views/timeline_paint.h"

#include <algorithm>
#include <cmath>

namespace kprof::gui::timeline
{
namespace
{
// For drawing many rectangles in a row. Reserving space for all of them together costs a fraction of
// adding them one by one, and a zoomed out timeline has tens of thousands.
class RectBatch
{
public:
    explicit RectBatch(ImDrawList* list) : list_(list) {}
    ~RectBatch() { release(); }
    RectBatch(const RectBatch&) = delete;
    RectBatch& operator=(const RectBatch&) = delete;

    void add(float x0, float y0, float x1, float y1, ImU32 color)
    {
        if (!left_)
        {
            list_->PrimReserve(kStep * 6, kStep * 4);
            left_ = kStep;
        }
        list_->PrimRect({ x0, y0 }, { x1, y1 }, color);
        --left_;
    }
    void release()
    {
        if (left_) list_->PrimUnreserve(left_ * 6, left_ * 4);
        left_ = 0;
    }

private:
    static constexpr int kStep = 256;
    ImDrawList* list_;
    int left_ = 0;
};

struct Rgb { float r, g, b; };
Rgb split(ImU32 c) { return { (float)(c >> IM_COL32_R_SHIFT & 0xFF), (float)(c >> IM_COL32_G_SHIFT & 0xFF), (float)(c >> IM_COL32_B_SHIFT & 0xFF) }; }
}

ImU32 mix(ImU32 a, ImU32 b, float share)
{
    const Rgb x = split(a), y = split(b);
    auto part = [&](float from, float to) { return (int)(from + (to - from) * share + 0.5f); };
    return IM_COL32(part(x.r, y.r), part(x.g, y.g), part(x.b, y.b), 255);
}

ImU32 inkOn(ImU32 background)
{
    auto linear = [](float c) { return (c / 255) * (c / 255); };    // an approximation that is good enough to choose between two colors
    const Rgb c = split(background);
    const float light = 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b);
    return light > 0.17f ? IM_COL32(12, 14, 18, 255) : IM_COL32(245, 247, 250, 255);
}

const LaneSpan* spanAt(std::span<const LaneSpan> spans, const Viewport& view, double x, double reach)
{
    const LaneSpan* best = nullptr;
    double bestDistance = 0;
    const int64_t from = view.timeAt(x - reach);
    for (auto it = std::ranges::lower_bound(spans, from, {}, &LaneSpan::t1); it != spans.end(); ++it)
    {
        const double x0 = view.xOf(it->t0), x1 = std::max(view.xOf(it->t1), x0 + 1);
        if (x0 > x + reach) break;
        double distance = x < x0 ? x0 - x : x > x1 ? x - x1 : 0;
        const bool idle = it->state == LaneState::Waiting || it->state == LaneState::Unknown;
        if (idle && distance > 0) continue;
        if (idle) distance = reach + 1;         // an idle span is only chosen if there is nothing else
        if (best && distance >= bestDistance) continue;
        best = &*it;
        bestDistance = distance;
    }
    return best;
}

void LanePainter::begin(ImDrawList* list, float left, const Viewport& view)
{
    list_ = list;
    left_ = left;
    view_ = &view;
}

float LanePainter::x(int64_t time) const
{
    // Limited, because a float loses precision with large values.
    return left_ + (float)std::clamp(std::floor(view_->xOf(time) + 0.5), -64.0, view_->width() + 64.0);
}

void LanePainter::flush(std::span<const Column> columns, Band band)
{
    const float least = std::max(1.0f, std::round(px(2)));
    float activeHeight = 0, readyHeight = 0;
    ImU32 color = 0;
    size_t start = 0;
    const float bottom = band.y + band.height;
    RectBatch rects(list_);
    auto emit = [&](size_t end) {
        const float x0 = left_ + (float)start, x1 = left_ + (float)end;
        if (activeHeight > 0) rects.add(x0, bottom - activeHeight, x1, bottom, color);
        if (readyHeight > 0) rects.add(x0, bottom - activeHeight - readyHeight, x1, bottom - activeHeight, palette().ready);
    };
    for (size_t i = 0; i < columns.size(); ++i)
    {
        const Column& column = columns[i];
        // Any activity must be visible, however short.
        const float active = column.active > 0 ? std::clamp((float)(int)(column.active * band.height + 0.5f), least, band.height) : 0;
        const float ready = column.ready > 0 ? std::min(std::max((float)(int)(column.ready * band.height + 0.5f), least), band.height - active) : 0;
        if (active == activeHeight && ready == readyHeight && column.color == color) continue;
        emit(i);
        start = i;
        activeHeight = active;
        readyHeight = ready;
        color = column.color;
    }
    emit(columns.size());
}

Band LanePainter::shape(LaneState state, Band band)
{
    const float height = state == LaneState::Ready ? std::round(band.height * 0.7f) : state == LaneState::Active ? band.height : std::round(px(2));
    return { band.y + band.height - height, height };
}

void LanePainter::bar(const LaneSpan& span, Band band, ImU32 color)
{
    const float x0 = std::max(x(span.t0), left_), end = std::min(x(span.t1), right());
    // A gap of one pixel separates neighbors with the same color.
    const float x1 = end - x0 >= 5 ? end - 1 : std::max(end, x0 + 1), bottom = band.y + band.height, top = shape(span.state, band).y;
    switch (span.state)
    {
    case LaneState::Active: list_->AddRectFilled({ x0, top }, { x1, bottom }, color); break;
    case LaneState::Ready: list_->AddRectFilled({ x0, top }, { x1, bottom }, palette().ready); break;
    case LaneState::Waiting: list_->AddRectFilled({ x0, top }, { end, bottom }, palette().waiting); break;
    case LaneState::Unknown:
        for (float at = x0, step = std::round(px(3)); at < end; at += step * 2)
            list_->AddRectFilled({ at, top }, { std::min(at + step, end), bottom }, palette().waiting);
        break;
    }
}

void LanePainter::strip(const VisibleLane& lane, Band band, float scale, ImU32 color)
{
    const std::span<const Column> columns = columnsOnScreen(lane, *view_, room_);
    // The columns go down from the top on the same scale as the lane, so that a few interrupts do not
    // look like many. When zoomed out nearly every column has some, so those shorter than a pixel are
    // fainter the less time they take, but always visible.
    constexpr float kLeast = 0.34f, kStep = 0.11f;
    constexpr int kSteps = 3;
    float height = 0;
    int step = 0;
    size_t start = 0;
    RectBatch rects(list_);
    auto emit = [&](size_t end) {
        if (height > 0) rects.add(left_ + (float)start, band.y, left_ + (float)end, band.y + height, height > 1 ? color : withAlpha(color, kLeast + kStep * (float)step));
    };
    for (size_t i = 0; i < columns.size(); ++i)
    {
        const float pixels = columns[i].active * scale, next = pixels > 0 ? std::clamp((float)(int)(pixels + 0.5f), 1.0f, band.height) : 0;
        const int nextStep = next == 1 ? std::min((int)(pixels * 4), kSteps) : 0;
        if (next == height && nextStep == step) continue;
        emit(i);
        start = i;
        height = next;
        step = nextStep;
    }
    emit(columns.size());
    for (const LaneSpan& span : lane.bars)
        rects.add(std::max(x(span.t0), left_), band.y, std::min(std::max(x(span.t1), x(span.t0) + 1), right()), band.y + band.height, color);
}

void LanePainter::plot(const StepSeries& values, const StepSeries* limit, uint64_t top, Band band, ImU32 color, ImU32 over)
{
    constexpr float kFill = 0.4f, kBetween = 0.22f, kLimit = 0.5f;
    const int width = (int)view_->width();
    const float bottom = band.y + band.height, edge = std::max(1.0f, std::round(px(1.5f)));
    const int64_t end = view_->visible().t1;
    // Any value above zero is visible, so only zero looks empty.
    auto heightOf = [&](uint64_t value) { return value ? std::max(std::round((float)((double)std::min(value, top) / (double)top) * band.height), edge) : 0.0f; };
    RectBatch rects(list_);
    for (int i = 0; i < width;)
    {
        const int64_t t0 = view_->timeAt(i), t1 = std::max(view_->timeAt(i + 1), t0 + 1);
        // One rectangle covers all the pixels until the next change.
        const int64_t change = std::min(values.changeAfter(t0), limit ? limit->changeAfter(t0) : INT64_MAX);
        const int next = change >= end ? width : change < t1 ? i + 1 : std::clamp((int)std::floor(view_->xOf(change)), i + 1, width);
        const float x0 = left_ + (float)i, x1 = left_ + (float)next;
        i = next;
        const std::optional<StepSeries::Extremes> value = values.within(t0, t1), most = limit ? limit->within(t0, t1) : std::nullopt;
        if (value)
        {
            const float low = heightOf(value->least), high = heightOf(value->most);
            const ImU32 ink = most && value->most > most->least ? over : color;
            rects.add(x0, bottom - low, x1, bottom, withAlpha(ink, kFill));
            if (high > low) rects.add(x0, bottom - high, x1, bottom - low, withAlpha(ink, kBetween));
            if (high > 0) rects.add(x0, bottom - high, x1, bottom - high + edge, ink);
        }
        if (most)
            if (const float at = std::floor(bottom - heightOf(most->least)); most->least < top || value) rects.add(x0, at, x1, at + 1, withAlpha(palette().text, kLimit));
    }
}

void LanePainter::outline(int64_t t0, int64_t t1, Band band, ImU32 color, float thickness)
{
    const float x0 = x(t0), x1 = std::max(x(t1), x0 + std::round(px(2)));
    if (x1 < left_ || x0 > right()) return;
    list_->AddRect({ x0, band.y }, { x1, band.y + band.height }, color, 0, thickness);
}

void LanePainter::write(std::span<const std::string> texts, float x0, float x1, Band band, ImU32 color)
{
    const float size = spanFontSize(), padding = std::round(px(5));
    for (const std::string& text : texts)
    {
        if (text.empty()) continue;
        const char *begin = text.data(), *end = begin + text.size();
        const ImVec2 extent = fonts().body->CalcTextSizeA(size, FLT_MAX, 0, begin, end);
        if (extent.x > x1 - x0 - padding * 2) continue;
        list_->AddText(fonts().body, size, { x0 + padding, std::floor(band.y + (band.height - extent.y) / 2) }, color, begin, end);
        return;
    }
}
}

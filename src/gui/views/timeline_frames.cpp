#include "gui/views/timeline_frames.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui::timeline
{
namespace
{
struct Bar
{
    float x0 = 0, x1 = 0, height = 0;
    uint32_t position = 0;
};

// For a bar higher than the scale: a cut near the top shows that it continues.
void cut(ImDrawList* list, float x0, float x1, float y)
{
    const float gap = std::max(1.0f, std::round(px(2)));
    list->AddRectFilled({ x0, y + gap * 2 }, { x1, y + gap * 3 }, palette().surface);
}
}

namespace
{
ImU32 slowColor(const SlowCauses* causes, uint32_t frame)
{
    if (!causes) return palette().critical;
    const auto found = causes->find(frame);
    return causeColor(found == causes->end() ? CauseGroup::Unknown : found->second);
}
}

float frameHeight(const FrameStrip& strip, int64_t ticks, float height)
{
    return std::max(1.0f, std::round((float)std::min(1.0, (double)ticks / (double)strip.ceiling) * height));
}

void paintFrames(LanePainter& painter, const Trace& trace, const FrameStrip& strip, std::span<const LaneSpan> spans, Band band,
    const SlowCauses* causes, std::optional<uint32_t> selected, std::optional<uint32_t> hovered)
{
    ImDrawList* list = painter.list();
    const Palette& p = palette();
    const ImU32 normal = mix(p.surface, p.muted, 0.62f), doubtful = mix(p.surface, p.muted, 0.35f);
    // Leaves space for the mark over the tallest bar.
    const float mark = std::round(px(4)), full = band.height - mark - 1, bottom = band.y + band.height;
    float lastMark = -1000;

    auto draw = [&](const Bar& bar) {
        const FrameWindow& window = strip.windows[bar.position];
        const float top = bottom - bar.height;
        const bool slow = window.verdict == FrameVerdict::Slow;
        if (isGap(window.verdict))
        {
            // It has nothing to be compared with, so it is shown as a stretch without frames.
            list->AddRectFilled({ bar.x0, bottom - full }, { bar.x1, bottom }, withAlpha(p.muted, 0.12f));
            list->AddLine({ bar.x0, bottom - 1 }, { bar.x1, bottom - 1 }, p.muted);
        }
        else
        {
            list->AddRectFilled({ bar.x0, top }, { bar.x1, bottom }, slow ? slowColor(causes, window.frame) : window.verdict == FrameVerdict::NotJudged || window.verdict == FrameVerdict::Away ? doubtful : normal);
            if (window.t1 - window.t0 > strip.ceiling) cut(list, bar.x0, bar.x1, top);
        }
        // The mark shows that a frame is slow without relying on color.
        const float middle = std::floor((bar.x0 + bar.x1) / 2);
        if (slow && middle - lastMark >= mark * 2)
        {
            list->AddTriangleFilled({ middle - mark, top - mark - 1 }, { middle + mark, top - mark - 1 }, { middle, top - 1 }, slowColor(causes, window.frame));
            lastMark = middle;
        }
    };

    Bar bar;
    bool open = false;
    auto close = [&] { if (open) draw(bar); open = false; };
    for (const LaneSpan& span : spans)
    {
        const FrameWindow& window = strip.windows[span.item];
        float x0 = std::max(painter.x(span.t0), painter.left()), x1 = std::min(std::max(painter.x(span.t1), x0 + 1), painter.right());
        if (x1 <= painter.left() || x0 >= painter.right()) continue;
        if (x1 - x0 >= 4) x1 -= 1;
        const float height = frameHeight(strip, window.t1 - window.t0, full);
        if (open && x0 < bar.x1)
        {
            // If it shares a pixel with the previous one, the tallest stays.
            if (height <= bar.height) { bar.x1 = std::max(bar.x1, x1); continue; }
            if (x0 <= bar.x0) { bar.height = height; bar.position = span.item; bar.x1 = std::max(bar.x1, x1); continue; }
            bar.x1 = x0;
        }
        close();
        bar = { x0, x1, height, span.item };
        open = true;
    }
    close();

    // The local median that each frame was compared with, as a stepped line.
    float x0 = 0, x1 = 0, y = -1;
    auto line = [&] {
        if (y < 0) return;
        list->AddRectFilled({ x0, y - 1 }, { x1, y + 1 }, withAlpha(p.surface, 0.55f));
        list->AddRectFilled({ x0, y }, { x1, y + 1 }, p.text);
    };
    for (const LaneSpan& span : spans)
    {
        const int64_t median = strip.windows[span.item].median;
        const float next = median ? bottom - frameHeight(strip, median, full) : -1;
        const float from = std::max(painter.x(span.t0), painter.left()), to = std::min(painter.x(span.t1), painter.right());
        if (next != y || from > x1 + 1) { line(); x0 = from; y = next; }
        x1 = std::max(to, x0);
    }
    line();

    auto frame = [&](std::optional<uint32_t> position, ImU32 color, float thickness) {
        if (!position || *position >= strip.windows.size()) return;
        const FrameWindow& window = strip.windows[*position];
        const float height = isGap(window.verdict) ? full : frameHeight(strip, window.t1 - window.t0, full);
        painter.outline(window.t0, window.t1, { bottom - height - 1, height + 1 }, color, thickness);
    };
    frame(hovered, withAlpha(p.text, 0.8f), 1);
    frame(selected, p.accent, std::round(px(2)));

    for (const LaneSpan& span : spans)
    {
        const FrameWindow& window = strip.windows[span.item];
        if (!isGap(window.verdict)) continue;
        const std::string length = formatDuration(trace, window.t1 - window.t0), name = window.verdict == FrameVerdict::Idle ? "Nothing to draw" : "Pause";
        const std::string texts[] = { name + ": no frames for " + length, name + ": " + length };
        painter.write(texts, std::max(painter.x(window.t0), painter.left()), std::min(painter.x(window.t1), painter.right()), band, p.muted);
    }
}

RulerTicks rulerTicks(const Trace& trace, const Viewport& view)
{
    // The step is 1, 2 or 5 followed by zeros, large enough for the labels not to touch.
    const double least = px(112) * view.ticksPerPixel() / (double)trace.frequency;
    double step = std::pow(10, std::floor(std::log10(least)));
    for (double factor : { 2.0, 2.5, 2.0 })
        if (step < least) step *= factor;
    RulerTicks ticks;
    ticks.step = std::max<int64_t>(1, std::llround(step * (double)trace.frequency));
    ticks.seconds = step >= 0.0999;
    const double unit = ticks.seconds ? step : step * 1000;
    ticks.decimals = std::max(0, (int)std::ceil(-std::log10(unit) - 1e-6));
    const int64_t offset = std::max<int64_t>(0, view.visible().t0 - trace.start);
    ticks.first = trace.start + offset / ticks.step * ticks.step;
    return ticks;
}

std::string rulerTime(const Trace& trace, const RulerTicks& ticks, int64_t time)
{
    const double ms = trace.ms(time - trace.start);
    std::string number = std::format("{:.{}f}", ticks.seconds ? ms / 1000 : ms, ticks.decimals);
    const size_t end = std::min(number.find('.'), number.size());
    for (size_t at = end; at > 3; at -= 3) number.insert(at - 3, 1, ',');
    return number + (ticks.seconds ? " s" : " ms");
}

void paintRuler(LanePainter& painter, const Trace& trace, const RulerTicks& ticks, Band band, std::span<const std::pair<float, float>> covered)
{
    ImDrawList* list = painter.list();
    const int64_t end = painter.view().visible().t1;
    const float bottom = band.y + band.height, size = spanFontSize();
    for (int64_t time = ticks.first; time <= end; time += ticks.step)
    {
        const float x = painter.x(time);
        list->AddRectFilled({ x, bottom - std::round(px(6)) }, { x + 1, bottom }, palette().muted);
        for (int i = 1; i < 5; ++i)
        {
            const float minor = painter.x(time + ticks.step * i / 5);
            list->AddRectFilled({ minor, bottom - std::round(px(3)) }, { minor + 1, bottom }, palette().waiting);
        }
        const std::string label = rulerTime(trace, ticks, time);
        const float at = x + px(4), width = fonts().body->CalcTextSizeA(size, FLT_MAX, 0, label.data(), label.data() + label.size()).x;
        // A figure that is partly covered could be misread.
        const bool hidden = std::ranges::any_of(covered, [&](const auto& c) { return at < c.second && at + width > c.first; });
        if (x >= painter.left() && at + width <= painter.right() && !hidden)
            list->AddText(fonts().body, size, { at, band.y + px(2) }, palette().muted, label.data(), label.data() + label.size());
    }
}

void paintGrid(LanePainter& painter, const RulerTicks& ticks, Band band)
{
    const int64_t end = painter.view().visible().t1;
    for (int64_t time = ticks.first; time <= end; time += ticks.step)
        if (const float x = painter.x(time); x >= painter.left())
            painter.list()->AddRectFilled({ x, band.y }, { x + 1, band.y + band.height }, withAlpha(palette().grid, 0.7f));
}

void paintOverview(ImDrawList* list, ImVec2 at, ImVec2 size, const Trace& trace, const SystemLanes& lanes, const FrameStrip* strip,
    const SlowCauses* causes, const Viewport& view, TimeRange selected)
{
    const Palette& p = palette();
    const ImVec2 end{ at.x + size.x, at.y + size.y };
    const double whole = (double)std::max<int64_t>(trace.end - trace.start, 1);
    auto x = [&](int64_t time) { return std::round(at.x + (float)std::clamp((double)(time - trace.start) / whole, 0.0, 1.0) * size.x); };
    list->AddRectFilled(at, end, p.panel, px(3));

    const float bucket = size.x / kLoadBuckets, bottom = end.y;
    float last = -1;
    for (float column = 0; column < size.x; ++column)
    {
        const size_t first = std::min((size_t)(column / bucket), kLoadBuckets - 1), after = std::min((size_t)((column + 1) / bucket), kLoadBuckets - 1);
        const float busy = *std::max_element(lanes.load.begin() + (ptrdiff_t)first, lanes.load.begin() + (ptrdiff_t)after + 1);
        list->AddRectFilled({ at.x + column, bottom - std::round(busy * (size.y - px(5))) }, { at.x + column + 1, bottom }, withAlpha(p.muted, 0.28f));
    }
    if (strip)
        for (uint32_t position : strip->slow)
        {
            const float mark = x(strip->windows[position].t0);
            if (mark == last) continue;
            last = mark;
            list->AddRectFilled({ mark, at.y }, { mark + std::max(1.0f, std::round(px(1.5f))), at.y + std::round(px(5)) }, slowColor(causes, strip->windows[position].frame));
        }

    if (selected != view.whole()) list->AddRectFilled({ x(selected.t0), at.y }, { std::max(x(selected.t1), x(selected.t0) + 2), bottom }, withAlpha(p.accent, 0.3f));
    if (view.showsAll()) return;
    const TimeRange visible = view.visible();
    float x0 = x(visible.t0), x1 = x(visible.t1);
    // When zoomed in, the visible range would be thinner than a pixel here, and it is what shows the position in the capture.
    if (const float least = std::round(px(6)); x1 - x0 < least)
    {
        x0 = std::clamp(std::round((x0 + x1 - least) / 2), at.x, std::max(at.x, end.x - least));
        x1 = x0 + least;
    }
    list->AddRectFilled({ at.x, at.y }, { x0, bottom }, withAlpha(p.surface, 0.55f));
    list->AddRectFilled({ x1, at.y }, { end.x, bottom }, withAlpha(p.surface, 0.55f));
    list->AddRect({ x0, at.y }, { x1, bottom }, p.text, px(2), std::max(1.0f, std::round(px(1))));
}
}

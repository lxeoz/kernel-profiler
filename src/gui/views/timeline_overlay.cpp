#include "gui/views/timeline_overlay.h"
#include "gui/views/timeline_text.h"

#include <algorithm>
#include <cmath>

namespace kprof::gui::timeline
{
namespace
{
constexpr double kRelevantCause = 0.25;     // share of the main cause; smaller ones would clutter the picture

float line(float value) { return std::max(1.0f, std::round(px(value))); }

ImU32 segmentColor(SegmentKind kind)
{
    const Palette& p = palette();
    switch (kind)
    {
    case SegmentKind::Running:   return p.running;
    case SegmentKind::Interrupt: return p.interrupt;
    case SegmentKind::Ready:     return p.ready;
    case SegmentKind::Disk:
    case SegmentKind::FileCall:
    case SegmentKind::HardFault: return p.disk;
    case SegmentKind::VideoMemory:
    case SegmentKind::Gpu:       return p.gpu;
    case SegmentKind::Timer:
    case SegmentKind::Vsync:     return p.pause;
    case SegmentKind::Unknown:   break;
    }
    return p.waiting;
}

// The lane of a thread or, if it is not on screen, the lane of the CPU where it ran.
const Row* rowOf(const Trace& trace, const RowList& rows, uint32_t thread, uint32_t run)
{
    if (const Row* row = rows.thread(thread)) return row;
    return run < trace.schedule.runs.size() && trace.schedule.runs[run].thread == thread ? rows.cpu(trace.schedule.runs[run].cpu) : nullptr;
}

Band bandOf(const Row& row, float top) { return { top + row.y, row.height }; }
}

FramePath makePath(const WakeChain* chain, const SlowFrame* slow)
{
    FramePath path{ .chain = chain, .slow = slow };
    if (!chain) return path;
    path.culprits.resize(chain->segments.size());
    if (!slow || slow->causes.empty()) return path;
    // What is not explained is not marked, but it can be larger than all the causes, and then none of them made the frame slow.
    const int64_t largest = slow->category == CauseCategory::Unknown ? std::max(slow->causes[0].excess, slow->unexplained.excess) : slow->causes[0].excess;
    for (const FrameCause& cause : slow->causes)
        if (!cause.induced && (double)cause.excess >= kRelevantCause * (double)largest)
            for (uint32_t segment : cause.segments)
                if (segment < path.culprits.size()) path.culprits[segment] = true;
    return path;
}

void paintPath(LanePainter& painter, const Trace& trace, const FramePath& path, FrameNamer& names, Band band, uint32_t hovered)
{
    if (!path.chain) return;
    const auto& segments = path.chain->segments;
    const uint32_t own = path.chain->hops.empty() ? kNoIndex : path.chain->hops[0].thread;
    ImDrawList* list = painter.list();
    float last = painter.left();
    for (uint32_t i = 0; i < segments.size(); ++i)
    {
        const ChainSegment& s = segments[i];
        const float x0 = std::max(painter.x(s.t0), painter.left()), end = std::min(painter.x(s.t1), painter.right());
        // When several segments share a pixel, only the ones that explain something are still drawn.
        if (end <= painter.left() || x0 >= painter.right() || (end <= last && !path.culprits[i])) continue;
        const float x1 = std::max(end - x0 >= 5 ? end - 1 : end, x0 + 1);
        last = std::max(last, end);
        const ImU32 color = path.culprits[i] ? segmentColor(s.kind) : mix(segmentColor(s.kind), palette().surface, 0.5f);
        list->AddRectFilled({ x0, band.y }, { x1, band.y + band.height }, color);
        if (path.culprits[i]) list->AddRectFilled({ x0, band.y + band.height - line(3) }, { std::max(x1, x0 + line(2)), band.y + band.height }, palette().critical);
        if (i == hovered) list->AddRect({ x0, band.y }, { x1, band.y + band.height }, palette().text, 0, line(1));
        if (x1 - x0 < spanFontSize() * 1.6f) continue;
        const std::string text = segmentText(trace, s, names, s.thread == own), texts[] = { text, text.substr(0, text.find(", ")), text.substr(0, text.find_first_of(":,")) };
        painter.write(texts, x0, x1, band, inkOn(color));
    }
}

uint32_t segmentAt(const Viewport& view, const FramePath& path, double x)
{
    if (!path.chain) return kNoIndex;
    const auto& segments = path.chain->segments;
    const int64_t from = view.timeAt(x - 1), to = view.timeAt(x + 1);
    auto it = std::ranges::upper_bound(segments, from, {}, &ChainSegment::t1);
    if (it == segments.end() || it->t0 > to) return kNoIndex;
    auto best = it;
    for (; it != segments.end() && it->t0 <= to; ++it)
        if (path.culprits[(size_t)(it - segments.begin())]) best = it;
    return (uint32_t)(best - segments.begin());
}

void paintPathOnLanes(LanePainter& painter, const Trace& trace, const RowList& rows, float top, const FramePath& path)
{
    if (!path.chain) return;
    ImDrawList* list = painter.list();
    const Row* previous = nullptr;
    float lastLink = -1000;
    for (size_t i = 0; i < path.chain->segments.size(); ++i)
    {
        const ChainSegment& s = path.chain->segments[i];
        const Row* row = rowOf(trace, rows, s.thread, s.run);
        const Row* from = std::exchange(previous, row ? row : previous);
        if (!row) continue;
        const float x0 = painter.x(s.t0), x1 = painter.x(s.t1);
        if (x1 < painter.left() || x0 > painter.right()) continue;
        const Band band = bandOf(*row, top);
        if (from && from != row && x0 >= painter.left() && x0 - lastLink >= 2)
        {
            const Band other = bandOf(*from, top);
            const bool down = band.y > other.y;
            const float y0 = down ? other.y + other.height : other.y, y1 = down ? band.y : band.y + band.height;
            list->AddRectFilled({ x0, std::min(y0, y1) }, { x0 + line(1.5f), std::max(y0, y1) }, withAlpha(palette().accent, 0.75f));
            lastLink = x0;
        }
        if (path.culprits[i] && x1 - x0 >= px(8)) painter.outline(s.t0, s.t1, band, palette().critical, line(2));
        else if (path.culprits[i])
        {
            // Only the top and bottom edges, because a whole frame would cover short runs.
            const float from0 = std::max(x0, painter.left()), to = std::min(std::max(x1, x0 + 1), painter.right());
            list->AddRectFilled({ from0, band.y }, { to, band.y + line(2) }, palette().critical);
            list->AddRectFilled({ from0, band.y + band.height - line(2) }, { to, band.y + band.height }, palette().critical);
        }
        else if (x1 - x0 >= 1) list->AddRectFilled({ std::max(x0, painter.left()), band.y + band.height }, { std::min(x1, painter.right()), band.y + band.height + line(2) }, palette().accent);
    }
}

void paintWake(LanePainter& painter, const Trace& trace, const RowList& rows, float top, uint32_t index, bool onCpu, bool strong)
{
    const Run& run = trace.schedule.runs[index];
    if (run.wake >= trace.schedule.wakes.size()) return;
    const Wake& wake = trace.schedule.wakes[run.wake];
    const Row* target = onCpu ? rows.cpu(run.cpu) : rows.thread(run.thread);
    const bool interrupt = wake.interrupt < trace.interrupts.size();
    if (!interrupt && wake.waker >= trace.threads.size()) return;
    // Starts at the lane of the waking thread if it is on screen. An interrupt belongs to no thread.
    const Row* source = interrupt || onCpu ? nullptr : rows.thread(wake.waker);
    if (!source) source = rows.cpu(wake.cpu);
    if (!source || !target) return;

    ImDrawList* list = painter.list();
    const float x0 = painter.x(wake.time), x1 = std::max(painter.x(run.t0), x0);
    const Band from = bandOf(*source, top), to = bandOf(*target, top);
    const float y0 = std::floor(interrupt ? from.y + px(3) : from.y + from.height / 2), y1 = std::floor(to.y + to.height / 2);
    const float width = line(strong ? 2.0f : 1.5f), arrow = std::round(px(5));
    const ImU32 color = palette().text, halo = withAlpha(palette().surface, 0.8f);
    auto rect = [&](float ax, float ay, float bx, float by) {
        list->AddRectFilled({ ax - 1, ay - 1 }, { bx + 1, by + 1 }, halo);
        list->AddRectFilled({ ax, ay }, { bx, by }, color);
    };
    if (source != target) rect(x0, std::min(y0, y1), x0 + width, std::max(y0, y1));
    const float down = y1 >= y0 ? 1.0f : -1.0f;
    if (x1 - x0 > arrow * 2)
    {
        // The stretch between the wake and the run is the time that the thread was ready.
        rect(x0, y1, x1 - arrow, y1 + width);
        list->AddTriangleFilled({ x1 - arrow, y1 - arrow + width / 2 }, { x1, y1 + width / 2 }, { x1 - arrow, y1 + arrow + width / 2 }, color);
    }
    else if (source != target)
    {
        const float tip = down > 0 ? to.y : to.y + to.height, middle = x0 + width / 2;
        ImVec2 a{ middle - arrow, tip - arrow * down }, b{ middle + arrow, tip - arrow * down };
        if (down < 0) std::swap(a, b);
        list->AddTriangleFilled(a, b, { middle, tip }, color);
    }
    list->AddCircleFilled({ x0 + width / 2, y0 }, px(4.5f), halo);
    list->AddCircleFilled({ x0 + width / 2, y0 }, px(3.5f), color);
}

void paintRange(LanePainter& painter, TimeRange range, Band band)
{
    ImDrawList* list = painter.list();
    const float x0 = std::clamp(painter.x(range.t0), painter.left(), painter.right()), x1 = std::clamp(painter.x(range.t1), painter.left(), painter.right());
    const float bottom = band.y + band.height;
    const ImU32 shade = withAlpha(palette().surface, 0.6f);
    list->AddRectFilled({ painter.left(), band.y }, { x0, bottom }, shade);
    list->AddRectFilled({ x1, band.y }, { painter.right(), bottom }, shade);
    const float edge = line(1.5f);
    if (x0 > painter.left()) list->AddRectFilled({ x0 - edge, band.y }, { x0, bottom }, palette().accent);
    if (x1 < painter.right()) list->AddRectFilled({ x1, band.y }, { x1 + edge, bottom }, palette().accent);
}

void paintWindow(LanePainter& painter, const FrameWindow& window, Band band)
{
    const float x0 = painter.x(window.t0), x1 = std::max(painter.x(window.t1), x0 + 1);
    if (x1 < painter.left() || x0 > painter.right()) return;
    ImDrawList* list = painter.list();
    const float bottom = band.y + band.height;
    list->AddRectFilled({ std::max(x0, painter.left()), band.y }, { std::min(x1, painter.right()), bottom }, withAlpha(palette().accent, 0.10f));
    for (float x : { x0, x1 })
        if (x >= painter.left() && x <= painter.right()) list->AddRectFilled({ x, band.y }, { x + 1, bottom }, withAlpha(palette().accent, 0.8f));
}

void paintMarks(LanePainter& painter, std::span<const PcEvent> events, Band band)
{
    for (const PcEvent& event : events)
    {
        const float x = painter.x(event.time);
        if (event.kind == PcEventKind::Marked && x >= painter.left() && x < painter.right()) painter.list()->AddRectFilled({ x, band.y }, { x + std::round(px(1)), band.y + band.height }, withAlpha(palette().warning, 0.75f));
    }
}

void paintFlags(LanePainter& painter, std::span<const PcEvent> events, Band ruler)
{
    ImDrawList* list = painter.list();
    const float bottom = ruler.y + ruler.height, size = std::round(px(8));
    float last = -FLT_MAX;
    for (const PcEvent& event : events)
    {
        const float x = painter.x(event.time);
        if (event.kind == PcEventKind::Marked || x < painter.left() || x >= painter.right() || x == last) continue;
        last = x;
        list->AddRectFilled({ x, bottom - std::round(px(5)) }, { x + std::round(px(1)), bottom }, palette().muted);
    }
    // Drawn in a second pass, so that the flags are over the notches.
    for (const PcEvent& event : events)
    {
        const float x = painter.x(event.time);
        if (event.kind != PcEventKind::Marked || x < painter.left() || x >= painter.right()) continue;
        list->AddRectFilled({ x, ruler.y }, { x + std::round(px(1)), bottom }, palette().warning);
        list->AddTriangleFilled({ x, ruler.y }, { x + size, ruler.y + size / 2 }, { x, ruler.y + size }, palette().warning);
    }
}

std::span<const PcEvent> eventsAt(const Viewport& view, std::span<const PcEvent> events, double x)
{
    const double reach = px(5);
    const auto first = std::ranges::lower_bound(events, view.timeAt(x - reach), {}, &PcEvent::time), last = std::ranges::upper_bound(events, view.timeAt(x + reach), {}, &PcEvent::time);
    return first < last ? std::span(first, last) : std::span<const PcEvent>();
}
}

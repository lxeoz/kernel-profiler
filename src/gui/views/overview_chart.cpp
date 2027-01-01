#include "gui/views/overview_chart.h"
#include "analysis/cause_evidence.h"
#include "gui/views/findings_list.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr size_t kColumns = 4096;
constexpr float kHeight = 150, kGutter = 44, kMargin = 14;      // px at 96 DPI

struct Plot
{
    float left = 0, right = 0, top = 0, bottom = 0;
    double highest = 1, seconds = 1;
    ChartPen pen;
    float px(float value) const { return value * pen.unit; }
    ImVec2 sizeOf(const std::string& value) const
    {
        const ImVec2 size = fonts().body->CalcTextSizeA(pen.textSize, FLT_MAX, 0, value.data(), value.data() + value.size());
        return { std::ceil(size.x), size.y };
    }
    void write(ImVec2 at, ImU32 color, const std::string& value) const { pen.list->AddText(fonts().body, pen.textSize, { std::round(at.x), std::round(at.y) }, color, value.data(), value.data() + value.size()); }
    float y(double ms) const { return bottom - (float)(std::clamp(ms / highest, 0.0, 1.0)) * (bottom - top); }
    float x(double at) const { return left + (float)(at / seconds) * (right - left); }
};

// The step between marks, round for a clock and not only for a decimal scale: 15 s, 1 min.
double clockStep(double seconds, double marks)
{
    if (seconds / marks < 5) return niceStep(seconds, marks);
    for (double step : { 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0, 900.0, 1800.0 })
        if (seconds / step <= marks) return step;
    return 3600;
}

std::string clockText(double at, double whole, double step)
{
    if (whole < 120) return std::format("{:.{}f} s", at, step < 1 ? (int)std::ceil(-std::log10(step) - 1e-9) : 0);
    const int64_t seconds = std::llround(at);
    return seconds >= 3600 ? std::format("{}:{:02}:{:02}", seconds / 3600, seconds / 60 % 60, seconds % 60) : std::format("{}:{:02}", seconds / 60, seconds % 60);
}

void drawScales(const Plot& plot)
{
    const Palette& p = palette();
    ImDrawList* list = plot.pen.list;
    const double step = niceStep(plot.highest, 3);
    for (int i = 0; i * step <= plot.highest; ++i)
    {
        const float y = std::round(plot.y(i * step));
        list->AddRectFilled({ plot.left, y }, { plot.right, y + 1 }, p.grid);
        const std::string label = std::format("{:.{}f}", i * step, step < 1 ? 1 : 0) + (i ? "" : " ms");
        const ImVec2 size = plot.sizeOf(label);
        plot.write({ plot.left - plot.px(8) - size.x, y - size.y / 2 }, p.muted, label);
    }
    const double every = clockStep(plot.seconds, (plot.right - plot.left) / plot.px(100));
    for (int i = 0; i * every <= plot.seconds; ++i)
    {
        const std::string label = clockText(i * every, plot.seconds, every);
        const ImVec2 size = plot.sizeOf(label);
        const float x = std::round(plot.x(i * every));
        list->AddRectFilled({ x, plot.bottom }, { x + 1, plot.bottom + plot.px(4) }, p.muted);
        plot.write({ std::clamp(x - size.x / 2, plot.left, plot.right - size.x), plot.bottom + plot.px(5) }, p.muted, label);
    }
}

GameChart::Column merged(const GameChart& chart, const Plot& plot, float x)
{
    const double share = kColumns / (double)(plot.right - plot.left);
    const size_t first = std::min((size_t)(std::max(x - plot.left, 0.0f) * share), kColumns - 1);
    const size_t last = std::clamp((size_t)((x + 1 - plot.left) * share), first + 1, kColumns);
    GameChart::Column all;
    for (size_t i = first; i < last; ++i)
    {
        const GameChart::Column& c = chart.columns[i];
        all.broken |= c.broken;
        if (c.high <= 0) continue;
        all.low = all.high > 0 ? std::min(all.low, c.low) : c.low;
        all.high = std::max(all.high, c.high);
        all.last = c.last;
    }
    return all;
}

// In a muted color, so that the slow frames stand out.
void drawFrameTimes(const GameChart& chart, const Plot& plot)
{
    ImDrawList* list = plot.pen.list;
    const ImU32 color = withAlpha(palette().muted, 0.75f);
    std::vector<ImVec2> points;
    auto close = [&]
    {
        if (points.size() == 1) list->AddCircleFilled(points[0], plot.px(1.5f), color);
        else if (!points.empty()) list->AddPolyline(points.data(), (int)points.size(), color, plot.px(1.25f));
        points.clear();
    };
    for (float x = plot.left; x < plot.right; ++x)
    {
        const GameChart::Column c = merged(chart, plot, x);
        if (c.broken) close();
        if (c.high <= 0) continue;
        const float high = plot.y(c.high), low = plot.y(c.low);
        if (low - high >= 1) points.insert(points.end(), { ImVec2(x + 0.5f, high), ImVec2(x + 0.5f, low) });
        points.push_back({ x + 0.5f, plot.y(c.last) });
    }
    close();
}

struct Mark
{
    const GameChart::Slow* slow = nullptr;      // the worst of the ones that would overlap
    size_t others = 0;
    ImVec2 at;
};

template <class Wanted> std::vector<Mark> marksOf(const GameChart& chart, const Plot& plot, double secondsPerTick, int64_t start, Wanted wanted)
{
    std::vector<Mark> marks;
    float from = -1e9f;
    for (const GameChart::Slow& slow : chart.slow)
    {
        if (!wanted(slow.group)) continue;
        const ImVec2 at{ plot.x((double)(slow.t1 - start) * secondsPerTick), plot.y(slow.ms) };
        if (at.x - from >= plot.px(7)) marks.push_back({ &slow, 0, at }), from = at.x;
        else if (++marks.back().others; slow.ms > marks.back().slow->ms) marks.back().slow = &slow, marks.back().at = at;
    }
    return marks;
}

// A mark of a cause that is not highlighted: only shows where it is.
void drawFaint(const Mark& mark, const Plot& plot)
{
    plot.pen.list->AddRectFilled({ mark.at.x - plot.px(0.75f), mark.at.y }, { mark.at.x + plot.px(0.75f), plot.bottom }, withAlpha(palette().muted, 0.22f));
}

void drawMark(const Mark& mark, const Plot& plot, bool pointed)
{
    const Palette& p = palette();
    ImDrawList* list = plot.pen.list;
    const ImU32 color = causeColor(mark.slow->group);
    list->AddRectFilled({ mark.at.x - plot.px(0.75f), mark.at.y }, { mark.at.x + plot.px(0.75f), plot.bottom }, withAlpha(color, 0.55f));
    const float size = plot.px(pointed ? 5.5f : 4.5f);
    if (mark.slow->ms > plot.highest)           // an arrow: it is higher than the chart
        list->AddTriangleFilled({ mark.at.x - size, mark.at.y + size }, { mark.at.x + size, mark.at.y + size }, { mark.at.x, mark.at.y - size * 0.7f }, color);
    else
    {
        list->AddCircleFilled(mark.at, size + plot.px(1.5f), pointed ? p.text : p.panel);
        list->AddCircleFilled(mark.at, size, color);
        // Hollow when the cause is not known.
        if (mark.slow->group == CauseGroup::Unknown) list->AddCircleFilled(mark.at, size * 0.45f, p.panel);
    }
}

// Writes how long the longest frame was, because it may be higher than the scale.
void labelWorst(const std::vector<Mark>& marks, const Plot& plot)
{
    const auto worst = std::ranges::max_element(marks, {}, [](const Mark& m) { return m.slow->ms; });
    if (worst == marks.end()) return;
    const std::string label = std::format("{:.0f} ms", worst->slow->ms);
    const ImVec2 size = plot.sizeOf(label);
    const float y = std::max(worst->at.y - size.y / 2, plot.top - plot.px(6)), right = worst->at.x + plot.px(12), left = worst->at.x - plot.px(12) - size.x;
    // The label goes on the side where it covers fewer marks.
    const auto covered = [&](float x) {
        const float around = plot.px(5);
        return std::ranges::count_if(marks, [&](const Mark& m) { return m.at.x > x - around && m.at.x < x + size.x + around && m.at.y > y - around && m.at.y < y + size.y + around; });
    };
    const bool fits = right + size.x <= plot.right, before = !fits || (left >= plot.left && covered(left) < covered(right));
    const ImVec2 at{ before ? left : right, y };
    plot.pen.list->AddRectFilled({ at.x - plot.px(3), at.y }, { at.x + size.x + plot.px(3), at.y + size.y }, withAlpha(palette().panel, 0.8f), plot.px(3));
    plot.write(at, palette().text, label);
}

void describe(const Mark& mark, const Plot& plot, double at)
{
    const GameChart::Slow& slow = *mark.slow;
    if (!ImGui::BeginTooltip()) return;
    ImGui::PushTextWrapPos(px(420));
    ImGui::PushFont(fonts().strong, 0);
    text(std::format("{:.1f} ms", slow.ms));
    ImGui::PopFont();
    ImGui::SameLine(0, px(8));
    mutedText(std::format("instead of {:.1f}, at {}", slow.usual, plot.seconds < 120 ? std::format("{:.2f} s", at) : clockText(at, plot.seconds, 1)));
    legendItem(causeColor(slow.group), std::string(causeGroupTitle(slow.group)).c_str());
    text(slow.cause);
    if (mark.others) mutedText(std::format("And {} more slow {} right next to it.", formatCount(mark.others), mark.others == 1 ? "frame" : "frames"));
    mutedText("Click to see why, step by step.");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
}

GameChart gameChart(const Trace& trace, const GameStudy& study, FrameNamer& namer)
{
    GameChart chart{ .columns = std::vector<GameChart::Column>(kColumns), .process = study.process, .usual = study.stats.time.median, .start = trace.start,
        .seconds = std::max((double)(trace.end - trace.start) / (double)trace.frequency, 1e-6), .tick = 1 / (double)trace.frequency };
    const double length = (double)std::max<int64_t>(trace.end - trace.start, 1);
    bool broken = false;
    for (const FrameFacts& frame : study.series[study.main].frames)
    {
        if (!frame.counts()) { broken = true; continue; }
        const float ms = (float)trace.ms(frame.time());
        GameChart::Column& c = chart.columns[(size_t)(std::clamp((double)(frame.window.t1 - trace.start) / length, 0.0, 1.0) * (double)(kColumns - 1))];
        c.broken |= std::exchange(broken, false);
        c.low = c.high > 0 ? std::min(c.low, ms) : ms;
        c.high = std::max(c.high, ms);
        c.last = ms;
    }
    for (const SlowFrame& slow : study.frames().slow)
    {
        GameChart::Slow s{ .frame = slow.window.frame, .t0 = slow.window.t0, .t1 = slow.window.t1, .ms = trace.ms(slow.window.t1 - slow.window.t0), .usual = trace.ms(slow.typical),
            .group = causeGroup(slow), .cause = mainCauseText(trace, slow, namer) };
        ++chart.byCause[(size_t)s.group];
        chart.slow.push_back(std::move(s));
    }
    // A single freeze must not flatten all the others.
    chart.top = std::max(std::clamp(1.08 * study.stats.time.worst, 2 * chart.usual, 6 * chart.usual), 0.1);
    return chart;
}

CauseTally paintGameChart(const ChartPen& pen, const GameChart& chart, ImVec2 from, ImVec2 to)
{
    Plot plot{ .left = from.x, .right = to.x, .top = from.y, .bottom = to.y, .highest = chart.top, .seconds = chart.seconds, .pen = pen };
    plot.left = std::round(from.x + plot.px(kGutter));
    plot.right = std::round(to.x - plot.px(kMargin / 2));
    plot.top = std::round(from.y + plot.px(6));
    plot.bottom = std::round(to.y - plot.sizeOf("0").y - plot.px(5));
    if (chart.columns.empty() || plot.right - plot.left < plot.px(80) || plot.bottom <= plot.top) return {};
    drawScales(plot);
    drawFrameTimes(chart, plot);
    CauseTally seen{};
    const std::vector<Mark> marks = marksOf(chart, plot, chart.tick, chart.start, [](CauseGroup) { return true; });
    for (const Mark& mark : marks) drawMark(mark, plot, false), ++seen[(size_t)mark.slow->group];
    labelWorst(marks, plot);
    return seen;
}

void drawGameChart(ViewContext& context, const GameChart& chart, std::optional<CauseGroup> lit)
{
    if (chart.columns.empty()) return;
    const Trace& trace = context.trace();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, labels = smallSize("0").y + px(8);
    Plot plot{ .left = std::round(at.x + px(kGutter)), .right = std::round(at.x + width - px(kMargin)), .top = std::round(at.y + px(10)), .bottom = std::round(at.y + px(kHeight)),
        .highest = chart.top, .seconds = chart.seconds, .pen = { ImGui::GetWindowDrawList(), px(1) } };
    ImGui::PushFont(nullptr, kSmallSize);
    plot.pen.textSize = ImGui::GetFontSize();
    ImGui::PopFont();
    if (plot.right - plot.left < px(80)) return;
    ImGui::InvisibleButton("game", { width, px(kHeight) + labels });
    if (!ImGui::IsItemVisible()) return;
    const bool pointing = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
    const float mouse = ImGui::GetIO().MousePos.x;

    drawScales(plot);
    drawFrameTimes(chart, plot);
    const double tick = chart.tick;
    if (lit)
        for (const Mark& mark : marksOf(chart, plot, tick, trace.start, [&](CauseGroup group) { return group != lit; })) drawFaint(mark, plot);
    const std::vector<Mark> marks = marksOf(chart, plot, tick, trace.start, [&](CauseGroup group) { return !lit || group == lit; });
    const Mark* near = nullptr;
    if (pointing)
        for (const Mark& mark : marks)
            if (std::abs(mark.at.x - mouse) <= px(9) && (!near || std::abs(mark.at.x - mouse) < std::abs(near->at.x - mouse))) near = &mark;
    for (const Mark& mark : marks)
        if (&mark != near) drawMark(mark, plot, context.selection().frame == mark.slow->frame);
    if (near) drawMark(*near, plot, true);
    else if (!pointing) labelWorst(marks, plot);
    if (!pointing || mouse < plot.left || mouse >= plot.right) return;

    if (near)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        describe(*near, plot, (double)(near->slow->t0 - trace.start) / (double)trace.frequency);
        if (clicked) showEvidence(context, { .place = EvidencePlace::Stutters, .process = chart.process, .frame = near->slow->frame, .t0 = near->slow->t0, .t1 = near->slow->t1 });
        return;
    }
    const float x = std::floor(mouse);
    ImGui::GetWindowDrawList()->AddRectFilled({ x, plot.top }, { x + 1, plot.bottom }, withAlpha(palette().text, 0.35f));
    const GameChart::Column c = merged(chart, plot, x);
    const double seconds = (x - plot.left) / (plot.right - plot.left) * plot.seconds;
    const std::string when = plot.seconds < 120 ? std::format("{:.2f} s", seconds) : clockText(seconds, plot.seconds, 1);
    if (c.high <= 0) ImGui::SetTooltip("%s", when.c_str());
    else ImGui::SetTooltip("%s\n%s", when.c_str(), (c.high - c.low < 0.05f ? std::format("{:.1f} ms", c.high) : std::format("{:.1f} to {:.1f} ms", c.low, c.high)).c_str());
}
}

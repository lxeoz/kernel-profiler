#include "gui/session_chart.h"
#include "gui/views/chart_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr float kHeight = 130, kGutter = 52, kMargin = 14;      // px at 96 DPI

struct Plot
{
    float left = 0, right = 0, top = 0, bottom = 0;
    double highest = 1, seconds = 1;
    float y(double ms) const { return bottom - (float)std::clamp(ms / highest, 0.0, 1.0) * (bottom - top); }
    float x(double at) const { return left + (float)std::clamp(at / seconds, 0.0, 1.0) * (right - left); }
};

template <size_t N> double stepOf(double whole, double marks, const double (&steps)[N])
{
    for (const double step : steps)
        if (whole / step <= marks) return step;
    return std::ceil(whole / marks / steps[N - 1]) * steps[N - 1];
}

void drawScales(const Plot& plot)
{
    constexpr double kMs[] = { 5, 10, 20, 50, 100, 200, 500, 1000 }, kSeconds[] = { 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200 };
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const double step = stepOf(plot.highest, 4, kMs);
    for (int i = 0; i * step <= plot.highest; ++i)
    {
        const float y = std::round(plot.y(i * step));
        list->AddRectFilled({ plot.left, y }, { plot.right, y + 1 }, p.grid);
        const std::string label = std::format("{:.0f} ms", i * step);
        const ImVec2 size = smallSize(label);
        drawSmall(list, { plot.left - px(8) - size.x, y - size.y / 2 }, p.muted, label);
    }
    const double every = stepOf(plot.seconds, (plot.right - plot.left) / px(90), kSeconds);
    for (int i = 0; i * every <= plot.seconds; ++i)
    {
        const std::string label = clockText(i * every);
        const ImVec2 size = smallSize(label);
        const float x = std::round(plot.x(i * every));
        list->AddRectFilled({ x, plot.bottom }, { x + 1, plot.bottom + px(4) }, p.muted);
        drawSmall(list, { std::clamp(x - size.x / 2, plot.left, plot.right - size.x), plot.bottom + px(5) }, p.muted, label);
    }
}

// The stretches that are in a capture. The cause of the stutters outside them is not known.
void drawCaptured(const StoredSession& stored, const Plot& plot)
{
    for (const SessionCapture& capture : stored.session.captures)
    {
        const float from = plot.x(stored.session.seconds(capture.t0)), to = std::max(plot.x(stored.session.seconds(capture.t1)), from + px(2));
        ImGui::GetWindowDrawList()->AddRectFilled({ from, plot.top }, { to, plot.bottom }, withAlpha(palette().accent, 0.16f));
    }
}

struct Mark
{
    const SessionStutter* stutter = nullptr;        // the most relevant of the ones that would overlap
    uint32_t others = 0;
    ImVec2 at;
};

bool tellsMore(const SessionStutter& a, const SessionStutter& b)
{
    const bool known = a.known == SlowKnown::Explained, other = b.known == SlowKnown::Explained;
    return known != other ? known : a.ms > b.ms;
}

std::vector<Mark> marksOf(const StoredSession& stored, const SessionGameSummary& game, const Plot& plot)
{
    std::vector<Mark> marks;
    float from = -1e9f;
    for (const SessionStutter& stutter : game.stutters)
    {
        const ImVec2 at{ plot.x(stored.session.seconds(stutter.end)), plot.y(stutter.ms) };
        if (at.x - from >= px(7)) marks.push_back({ &stutter, 0, at }), from = at.x;
        else if (++marks.back().others; tellsMore(stutter, *marks.back().stutter)) marks.back().stutter = &stutter, marks.back().at = at;
    }
    return marks;
}

void drawMark(const Mark& mark, const Plot& plot, bool pointed)
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const bool known = mark.stutter->known == SlowKnown::Explained;
    const ImU32 color = known ? causeColor(mark.stutter->group) : p.muted;
    const float size = px(pointed ? 5.5f : 4.5f);
    list->AddRectFilled({ mark.at.x - px(0.75f), mark.at.y }, { mark.at.x + px(0.75f), plot.bottom }, withAlpha(color, known ? 0.55f : 0.3f));
    if (mark.stutter->ms > plot.highest)            // an arrow: it is higher than the chart
        list->AddTriangleFilled({ mark.at.x - size, mark.at.y + size }, { mark.at.x + size, mark.at.y + size }, { mark.at.x, mark.at.y - size * 0.7f }, color);
    else
    {
        list->AddCircleFilled(mark.at, size + px(1.5f), pointed ? p.text : p.panel);
        list->AddCircleFilled(mark.at, size, color);
        // Hollow when only its length is known.
        if (!known) list->AddCircleFilled(mark.at, size * 0.6f, p.panel);
    }
}

void describe(const StoredSession& stored, const Mark& mark, bool opens)
{
    const SessionStutter& stutter = *mark.stutter;
    if (!ImGui::BeginTooltip()) return;
    ImGui::PushTextWrapPos(px(420));
    ImGui::PushFont(fonts().strong, 0);
    text(std::format("{:.1f} ms", stutter.ms));
    ImGui::PopFont();
    ImGui::SameLine(0, px(8));
    mutedText(std::format("instead of {:.1f}, at {}", stutter.usualMs, clockText(stored.session.seconds(stutter.end))));
    if (stutter.known == SlowKnown::Explained)
    {
        legendItem(causeColor(stutter.group), stutter.title.c_str());
        if (!stutter.detail.empty() && stutter.detail != stutter.title) text(stutter.detail);
        if (!stutter.conclusive) mutedText("What the capture shows of this one is not conclusive.");
    }
    else text(std::string(slowKnownText(stutter.known)) + ".");
    if (mark.others) mutedText(std::format("And {} more slow {} right next to it.", formatCount(mark.others), mark.others == 1 ? "frame" : "frames"));
    if (opens) mutedText("Click to open its capture at this frame.");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// The top of the scale. A single freeze must not flatten all the others.
double highestOf(const SessionGameSummary& game)
{
    std::vector<double> ms;
    for (const SessionStutter& stutter : game.stutters) ms.push_back(stutter.ms);
    std::ranges::sort(ms);
    return std::max(std::min(ms.back() * 1.08, ms[ms.size() / 2] * 6), 10.0);
}
}

bool canOpen(const StoredSession& stored, const SessionStutter& stutter) { return stutter.capture < stored.captures.size() && !stored.captures[stutter.capture].empty(); }

const SessionStutter* drawSessionChart(const StoredSession& stored, const SessionGameSummary& game)
{
    if (game.stutters.empty()) return nullptr;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, labels = smallSize("0").y + px(8);
    const Plot plot{ .left = std::round(at.x + px(kGutter)), .right = std::round(at.x + width - px(kMargin)), .top = std::round(at.y + px(10)), .bottom = std::round(at.y + px(kHeight)),
        .highest = highestOf(game), .seconds = std::max(stored.summary.seconds, 1.0) };
    if (plot.right - plot.left < px(80)) return nullptr;
    ImGui::InvisibleButton("stutters", { width, px(kHeight) + labels });
    if (!ImGui::IsItemVisible()) return nullptr;
    const bool pointing = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
    const float mouse = ImGui::GetIO().MousePos.x;

    drawCaptured(stored, plot);
    drawScales(plot);
    const std::vector<Mark> marks = marksOf(stored, game, plot);
    const Mark* near = nullptr;
    if (pointing)
        for (const Mark& mark : marks)
            if (std::abs(mark.at.x - mouse) <= px(9) && (!near || std::abs(mark.at.x - mouse) < std::abs(near->at.x - mouse))) near = &mark;
    for (const Mark& mark : marks)
        if (&mark != near) drawMark(mark, plot, false);
    if (!near) return nullptr;
    drawMark(*near, plot, true);
    const bool opens = canOpen(stored, *near->stutter);
    describe(stored, *near, opens);
    if (opens) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return opens && clicked ? near->stutter : nullptr;
}
}

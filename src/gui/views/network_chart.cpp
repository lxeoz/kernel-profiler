#include "gui/views/network_chart.h"
#include "analysis/frame_stats.h"
#include "analysis/system_notes.h"
#include "gui/views/chart_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr float kGutter = 72, kTimesHeight = 18, kTitleHeight = 28, kNothingHeight = 40;
constexpr double kReceivedShare = 0.62;     // of the height; what is received matters most

double bytesOf(const TrafficPoint& point, bool sent) { return (double)(sent ? point.sent : point.received).bytes; }
double mostOf(const NetworkData& data, bool sent)
{
    double most = 0;
    for (const TrafficPoint& point : data.points) most = std::max(most, bytesOf(point, sent));
    return most;
}

// The next round figure in its unit, so that the scale is easy to read.
double roundScale(double bytesPerSecond)
{
    double unit = 1;
    while (unit < 1024.0 * 1024 * 1024 && bytesPerSecond >= 1000 * unit) unit *= 1024;
    const double step = niceStep(std::max(bytesPerSecond / unit, 1.0), 2);
    return std::max(1.0, std::ceil(bytesPerSecond / unit / step)) * step * unit;
}
}

ImU32 trafficColor(bool sent) { return palette().process[sent ? 2 : 1]; }

float NetworkChart::emptyHeight() { return px(12 + kTimesHeight); }
bool NetworkChart::hasTraffic(const NetworkData& data) { return mostOf(data, false) > 0 || mostOf(data, true) > 0; }

void NetworkChart::draw(ViewContext& context, const NetworkData& data, float height)
{
    const Trace& trace = context.trace();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::InvisibleButton("chart", { std::max(width, 1.0f), height });
    title_ = at.x;
    left_ = at.x + px(kGutter);
    right_ = at.x + width;
    if (right_ - left_ < px(80) || data.points.empty()) return;
    shown_ = data.shown;
    partSeconds_ = trace.ms(shown_.length()) / 1000 / (double)data.points.size();
    trackPointer(context);

    const double mostReceived = mostOf(data, false), mostSent = mostOf(data, true);
    const float plots = height - px(kTimesHeight);
    Plot received{ .top = at.y, .bottom = at.y + plots }, sent = received;
    if (mostReceived > 0 || mostSent > 0)
    {
        // A plot without traffic leaves its space to the other.
        const float first = mostReceived <= 0 ? px(kNothingHeight) : mostSent <= 0 ? plots - px(kNothingHeight) : std::round(plots * (float)kReceivedShare);
        received = drawPlot(data, false, mostReceived, at.y, first);
        sent = drawPlot(data, true, mostSent, at.y + first, plots - first);
        drawPauses(trace, data, received);
    }
    else ImGui::GetWindowDrawList()->AddLine({ left_, sent.bottom }, { right_, sent.bottom }, palette().grid);
    drawTimes(trace, sent.bottom);

    ImDrawList* list = ImGui::GetWindowDrawList();
    const Palette& p = palette();
    const TimeRange marked = dragging_ ? TimeRange{ std::min(from_, to_), std::max(from_, to_) } : context.selection().range;
    if (marked.t0 > shown_.t0 || marked.t1 < shown_.t1)
    {
        const float x0 = std::clamp(x(marked.t0), left_, right_), x1 = std::clamp(x(marked.t1), x0 + 1, right_ + 1);
        list->AddRectFilled({ x0, received.top }, { x1, sent.bottom }, withAlpha(p.accent, 0.14f));
        for (float edge : { x0, x1 }) list->AddLine({ edge, received.top }, { edge, sent.bottom }, withAlpha(p.accent, 0.6f));
    }
    const float mouse = ImGui::GetIO().MousePos.x;
    if (!dragging_ && ImGui::IsItemHovered() && mouse >= left_ && mouse < right_)
    {
        list->AddLine({ mouse, received.top }, { mouse, sent.bottom }, withAlpha(p.text, 0.4f));
        drawTooltip(trace, data);
    }
}

NetworkChart::Plot NetworkChart::drawPlot(const NetworkData& data, bool sent, double most, float top, float height) const
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const Plot plot{ .top = top + px(kTitleHeight), .bottom = top + height - px(12), .highest = roundScale(most / partSeconds_) };
    // The title has the color of its bars, both here and in the table.
    const std::string title = std::string(sent ? "Sent" : "Received") + (most > 0 ? "" : ": nothing");
    list->AddCircleFilled({ title_ + px(4), top + ImGui::GetTextLineHeight() / 2 + px(0.5f) }, px(4), trafficColor(sent));
    list->AddText({ title_ + px(15), top }, p.text, title.c_str());

    auto label = [&](double value, float y) {
        list->AddLine({ left_, y }, { right_, y }, p.grid);
        const std::string text = value > 0 ? rateText(value) : "0";
        const ImVec2 size = smallSize(text);
        drawSmall(list, { left_ - px(8) - size.x, y - size.y / 2 }, p.muted, text);
    };
    if (most > 0) label(plot.highest, plot.top);
    if (most > 0 && plot.bottom - plot.top > px(44)) label(plot.highest / 2, std::round((plot.top + plot.bottom) / 2));
    label(0, plot.bottom);

    const float column = (right_ - left_) / (float)data.points.size();
    for (size_t i = 0; i < data.points.size(); ++i)
    {
        const double bytes = bytesOf(data.points[i], sent);
        if (bytes <= 0) continue;
        // Any traffic leaves a visible mark, so that an empty place means that there was none.
        const float tall = std::max((float)(bytes / partSeconds_ / plot.highest) * (plot.bottom - plot.top), px(1.5f));
        list->AddRectFilled({ std::round(left_ + column * (float)i), plot.bottom - tall }, { std::max(std::round(left_ + column * (float)(i + 1)), std::round(left_ + column * (float)i) + 1), plot.bottom }, trafficColor(sent));
    }
    return plot;
}

void NetworkChart::drawPauses(const Trace& trace, const NetworkData& data, const Plot& received) const
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    float labelled = title_ + px(15) + ImGui::CalcTextSize("Received").x + px(12);
    for (const NetworkGap& gap : data.pace.gaps)
    {
        if (gap.t1 <= shown_.t0 || gap.t0 >= shown_.t1) continue;
        const float x0 = std::max(x(gap.t0), left_), x1 = std::min(std::max(x(gap.t1), x0 + px(2)), right_);
        list->AddRectFilled({ x0, received.top }, { x1, received.bottom }, withAlpha(p.text, 0.22f));
        list->AddRectFilled({ x0, received.top - px(2) }, { x1, received.top }, p.text);
        const std::string label = std::format("pause of {}", formatDuration(trace, gap.t1 - gap.t0));
        const float width = smallSize(label).x, at = std::clamp((x0 + x1 - width) / 2, left_, right_ - width);
        if (at < labelled) continue;
        drawSmall(list, { at, received.top - px(kTitleHeight - 2) }, p.text, label);
        labelled = at + width + px(12);
    }
}

void NetworkChart::drawTimes(const Trace& trace, float y) const
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const double first = trace.ms(shown_.t0 - trace.start) / 1000, length = trace.ms(shown_.length()) / 1000;
    const double step = niceStep(length, (right_ - left_) / px(90));
    const int digits = std::max(0, (int)-std::floor(std::log10(step) + 1e-9));
    for (double second = std::ceil(first / step) * step; second <= first + length; second += step)
    {
        const float at = left_ + (float)((second - first) / length) * (right_ - left_);
        const std::string label = std::format("{:.{}f} s", second, digits);
        const float half = smallSize(label).x / 2;
        list->AddLine({ at, y }, { at, y + px(3) }, p.waiting);
        if (at + half <= right_) drawSmall(list, { at - half, y + px(4) }, p.muted, label);
    }
}

void NetworkChart::drawTooltip(const Trace& trace, const NetworkData& data) const
{
    const int64_t time = timeAt(ImGui::GetIO().MousePos.x);
    const auto index = std::min((size_t)std::max(0.0, (double)(time - shown_.t0) / (double)shown_.length() * (double)data.points.size()), data.points.size() - 1);
    const TrafficPoint& point = data.points[index];
    if (!ImGui::BeginTooltip()) return;
    text(std::format("At {}, over {}", formatTime(trace, time), formatMs(1000 * partSeconds_)));
    for (bool sent : { false, true })
    {
        const NetworkAmount& amount = sent ? point.sent : point.received;
        legendItem(trafficColor(sent), sent ? "Sent" : "Received");
        ImGui::SameLine(px(110));
        text(amount.bytes || amount.packets ? std::format("{} ({}){}", rateText((double)amount.bytes / partSeconds_), sizeText(amount.bytes),
            amount.packets ? std::format(", {} UDP {}", formatCount(amount.packets), amount.packets == 1 ? "packet" : "packets") : "") : "nothing");
    }
    for (const NetworkGap& gap : data.pace.gaps)
        if (time >= gap.t0 && time < gap.t1) text(std::format("Nothing arrived for {}; a packet usually came every {}", formatDuration(trace, gap.t1 - gap.t0), formatDuration(trace, gap.usual)));
    ImGui::Spacing();
    mutedText("Drag to choose a range · Double click: whole capture");
    ImGui::EndTooltip();
}

void NetworkChart::trackPointer(ViewContext& context)
{
    const float mouse = std::clamp(ImGui::GetIO().MousePos.x, left_, right_);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        dragging_ = false;
        context.select([whole = TimeRange{ context.trace().start, context.trace().end }](Selection& s) { s.range = whole; s.frame.reset(); });
        return;
    }
    if (ImGui::IsItemActivated() && ImGui::GetIO().MouseDown[0]) from_ = to_ = timeAt(mouse);
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(4))) dragging_ = true;
    if (!dragging_) return;
    if (ImGui::IsItemActive())
    {
        to_ = timeAt(mouse);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        return;
    }
    // Applied on release, because the chart follows the range and would move under the pointer during the drag.
    dragging_ = false;
    if (from_ != to_) context.select([range = TimeRange{ std::min(from_, to_), std::max(from_, to_) }](Selection& s) { s.range = range; s.frame.reset(); });
}
}

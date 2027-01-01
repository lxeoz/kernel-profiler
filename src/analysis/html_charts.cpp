#include "analysis/html_charts.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof
{
namespace
{
constexpr double kWidth = 960, kLeft = 52, kRight = 12, kTop = 14, kBottom = 34;
constexpr double kPlotWidth = kWidth - kLeft - kRight;

struct Plot
{
    double height, fromX, toX, topY;            // in pixels the height; the others are values at the edges

    double x(double value) const { return kLeft + (value - fromX) / (toX - fromX) * kPlotWidth; }
    double y(double value) const { return kTop + (1 - std::min(value / topY, 1.0)) * (height - kTop - kBottom); }
    double bottom() const { return height - kBottom; }
};

std::string number(double value, double step) { return std::format("{:.{}f}", value, step >= 1 ? 0 : step >= 0.1 ? 1 : 2); }

std::string open(double height, std::string_view label)
{
    return std::format("<svg viewBox=\"0 0 {:.0f} {:.0f}\" role=\"img\" aria-label=\"{}\">\n", kWidth, height, label);
}

void addScaleY(std::string& svg, const Plot& plot, double step, std::string_view unit)
{
    for (int i = 0; i * step <= plot.topY * 1.0001; ++i)
    {
        const double y = plot.y(i * step);
        svg += std::format("<line class=\"{}\" x1=\"{:.0f}\" x2=\"{:.0f}\" y1=\"{:.1f}\" y2=\"{:.1f}\"/>", i ? "grid" : "axis", kLeft, kWidth - kRight, y, y);
        svg += std::format("<text class=\"tick\" x=\"{:.0f}\" y=\"{:.1f}\" text-anchor=\"end\">{}{}</text>\n", kLeft - 8, y + 4, number(i * step, step), i ? unit : "");
    }
}

void addScaleX(std::string& svg, const Plot& plot, double step, std::string_view unit)
{
    for (double at = std::ceil(plot.fromX / step) * step; at <= plot.toX * 1.0001; at += step)
        svg += std::format("<text class=\"tick\" x=\"{:.1f}\" y=\"{:.1f}\" text-anchor=\"middle\">{}{}</text>\n", std::min(plot.x(at), kWidth - 20), plot.bottom() + 20, number(at, step), unit);
}
}

std::string frameTimeSvg(const Trace& trace, const FrameSeries& series, const FrameStats& stats, const std::vector<FrameMark>& slow)
{
    if (!stats.frames || series.frames.empty()) return {};
    auto seconds = [&](int64_t t) { return trace.ms(t - trace.start) / 1000; };
    double first = 0, last = 0;
    bool any = false;
    for (const FrameFacts& frame : series.frames)
        if (frame.counts()) first = any ? first : seconds(frame.window.t0), last = seconds(frame.window.t1), any = true;
    if (!any || last <= first) return {};

    // The scale fits nearly all the frames. A long freeze would flatten the rest, so it is cut and a note says so.
    const double wanted = std::max({ stats.time.median * 2.5, stats.time.p99 * 1.4, 1.0 }), top = std::min(wanted, std::max(stats.time.worst * 1.05, stats.time.median * 2));
    const double step = niceStep(top, 4);
    Plot plot{ .height = 250, .fromX = first, .toX = last, .topY = std::ceil(top / step) * step };
    std::string svg = open(plot.height, std::format("Time that each frame took. Half of them took {:.1f} ms or less and the longest {:.1f} ms.", stats.time.median, stats.time.worst));
    addScaleY(svg, plot, step, " ms");
    addScaleX(svg, plot, niceStep(last - first, 8), " s");

    // One unit of width can hold many frames: it is drawn from the shortest to the longest.
    struct Column { double low = 0, high = 0, opening = 0, closing = 0; bool used = false; };
    std::vector<Column> columns((size_t)kPlotWidth + 1);
    for (const FrameFacts& frame : series.frames)
    {
        if (!frame.counts()) continue;
        const size_t at = std::min((size_t)std::max(plot.x(seconds(frame.window.t1)) - kLeft, 0.0), columns.size() - 1);
        const double ms = trace.ms(frame.time());
        Column& column = columns[at];
        if (!column.used) column = { ms, ms, ms, ms, true };
        column.low = std::min(column.low, ms);
        column.high = std::max(column.high, ms);
        column.closing = ms;
    }
    std::string path;
    for (size_t i = 0; i < columns.size(); ++i)
    {
        const Column& c = columns[i];
        if (!c.used) continue;
        path += std::format("{}{:.0f},{:.1f}", path.empty() ? "M" : "L", kLeft + (double)i, plot.y(c.opening));
        if (c.high > c.low) path += std::format("V{:.1f}V{:.1f}V{:.1f}", plot.y(c.low), plot.y(c.high), plot.y(c.closing));
    }
    svg += std::format("<path class=\"line\" d=\"{}\"/>\n", path);

    for (const FrameMark& mark : slow)
    {
        const double ms = trace.ms(mark.t1 - mark.t0), x = plot.x(seconds(mark.t1)), y = plot.y(ms);
        if (x < kLeft || x > kWidth - kRight + 0.5) continue;
        // The outer circle is invisible and makes the mark easier to point at.
        svg += std::format("<g class=\"{}\"><title>{}</title><circle class=\"hit\" cx=\"{:.1f}\" cy=\"{:.1f}\" r=\"12\"/><circle class=\"mark\" cx=\"{:.1f}\" cy=\"{:.1f}\" r=\"4\"/></g>\n", mark.cause, mark.label, x, y, x, y);
    }
    if (stats.time.worst > plot.topY)
        svg += std::format("<text class=\"tick\" x=\"{:.0f}\" y=\"{:.0f}\">Cut at {} ms; the longest took {:.0f} ms</text>\n", kLeft, kTop - 3, number(plot.topY, step), stats.time.worst);
    return svg + "</svg>\n";
}

std::string distributionSvg(const FrameStats& stats)
{
    const Distribution& d = stats.distribution;
    if (d.counts.empty() || d.step <= 0) return {};
    const size_t bars = d.counts.size() + (d.beyond ? 1 : 0);
    const double most = (double)std::max(*std::ranges::max_element(d.counts), d.beyond);
    const double to = d.from + d.step * (double)bars;
    const double share = 100.0 / (double)std::max<size_t>(stats.frames, 1), step = niceStep(most * share, 3);
    Plot plot{ .height = 190, .fromX = d.from, .toX = to, .topY = std::ceil(most * share / step) * step };
    std::string svg = open(plot.height, "How many frames took each time");
    addScaleY(svg, plot, step, "%");
    const double slot = kPlotWidth / (double)bars, gap = std::min(2.0, slot * 0.25), width = std::min(slot - gap, 24.0);
    for (size_t i = 0; i < bars; ++i)
    {
        const bool rest = i == d.counts.size();
        const size_t count = rest ? d.beyond : d.counts[i];
        if (!count) continue;
        const double x = kLeft + slot * (double)i + (slot - width) / 2, y = std::min(plot.y((double)count * share), plot.bottom() - 1.5), r = std::min({ 4.0, width / 2, plot.bottom() - y });
        const double from = d.from + d.step * (double)i;
        const std::string range = rest ? std::format("Longer than {} ms", number(from, d.step)) : std::format("From {} to {} ms", number(from, d.step), number(from + d.step, d.step));
        // Rounded only at the top, because the bar stands on the axis.
        svg += std::format("<g><title>{}: {} frames, {:.1f}%</title><rect class=\"hit\" x=\"{:.1f}\" y=\"{:.0f}\" width=\"{:.1f}\" height=\"{:.1f}\"/>"
            "<path class=\"bar\" d=\"M{:.1f},{:.1f}V{:.1f}Q{:.1f},{:.1f} {:.1f},{:.1f}H{:.1f}Q{:.1f},{:.1f} {:.1f},{:.1f}V{:.1f}Z\"/></g>\n",
            range, count, (double)count * share, kLeft + slot * (double)i, kTop, slot, plot.bottom() - kTop,
            x, plot.bottom(), y + r, x, y, x + r, y, x + width - r, x + width, y, x + width, y + r, plot.bottom());
    }
    addScaleX(svg, plot, niceStep(to - d.from, 8), " ms");
    return svg + "</svg>\n";
}
}

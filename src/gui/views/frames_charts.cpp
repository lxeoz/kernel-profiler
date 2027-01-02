#include "gui/views/frames_charts.h"
#include "analysis/frame_text.h"
#include "gui/views/chart_parts.h"
#include "gui/views/functions_scope.h"
#include "gui/widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr float kGutter = 40;                       // px at 96 DPI, for the scale at the left of the plots
constexpr float kMainHeight = 190, kSmallHeight = 84, kLimitHeight = 12;
constexpr float kMainGrowth = 330, kSmallGrowth = 80;       // px at 96 DPI, at most
constexpr double kWheelZoom = 1.25, kButtonZoom = 1.6, kPanShare = 0.1;

int digitsFor(double step) { return std::max(0, (int)-std::floor(std::log10(step) + 1e-9)); }
std::string msText(double ms, int digits) { return std::format("{:.{}f}", ms, digits); }

// The top of the scale, high enough for nearly all the frames. The few that do not fit are cut at the edge, so that they do not flatten the others.
double highestOf(const Spread& spread)
{
    const double enough = std::max(1.3 * spread.p99, 2 * spread.median);
    return std::max(spread.worst <= 1.5 * enough ? 1.08 * spread.worst : enough, 0.1);
}

void dashedLine(ImDrawList* list, float x0, float x1, float y, ImU32 color)
{
    for (float x = x0; x < x1; x += px(8)) list->AddLine({ x, y }, { std::min(x + px(4), x1), y }, color, px(1.5f));
}
}

ImU32 limitColor(FrameLimit limit)
{
    const Palette& p = palette();
    switch (limit)
    {
    case FrameLimit::Cpu:     return p.running;
    case FrameLimit::Gpu:     return p.gpu;
    case FrameLimit::Limiter: return p.pause;
    case FrameLimit::Vsync:   return p.process[2];
    default:                  return p.waiting;
    }
}

void FrameCharts::draw(ViewContext& context, const SharedFrames& data, const FrameStats& stats, float height)
{
    const Palette& p = palette();
    const Trace& trace = context.trace();
    trace_ = &trace;
    data_ = data;
    hovered_ = focused_ = false;
    left_ = ImGui::GetCursorScreenPos().x + px(kGutter);
    right_ = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (right_ - left_ < px(80)) return;
    view_.attach({ trace.start, trace.end }, trace.frequency);
    view_.resize((int)(right_ - left_));
    if (known_ != data->series.process) showFrames();
    reveal(context);

    const FrameStats& whole = data->whole;
    const bool busy = whole.cpu.count || whole.gpu.count, latency = whole.latency.count > 0;
    const float extra = natural_ > 0 ? std::max(height - natural_, 0.0f) : 0, small = std::min(extra * 0.2f, px(kSmallGrowth));
    const float main = std::min(extra - small * (float)(busy + latency), px(kMainGrowth));
    const float start = ImGui::GetCursorScreenPos().y;
    drawControls();
    float top = 0;
    {
        const std::vector<Line> lines{ { p.text, fps_ ? "FPS of each frame" : "Frame time, ms", FrameValue::Time } };
        const Plot plot = beginPlot("time", lines, stats.stutters ? &data->byCause : nullptr, px(kMainHeight) + main, fps_ ? data->highestFps : highestOf(whole.time), fps_);
        top = plot.top - px(4);
        drawTypical(plot, stats.time.median);
        drawLine(plot, lines[0]);
        drawSlow(plot);
        labelTypical(plot, stats.time.median);
        trackPointer(context);
        handleKeys(context);
    }
    if (data->series.limitsKnown && !data->series.onDemand)
    {
        drawLimits(stats);
        trackPointer(context);
    }
    if (busy)
    {
        std::vector<Line> lines;
        if (whole.cpu.count) lines.push_back({ p.running, "CPU busy", FrameValue::Cpu });
        if (whole.gpu.count) lines.push_back({ p.gpu, whole.gpuAtMost ? "GPU busy, at most" : "GPU busy", FrameValue::Gpu });
        const Plot plot = beginPlot("busy", lines, nullptr, px(kSmallHeight) + small, std::max(highestOf(whole.cpu), highestOf(whole.gpu)));
        for (const Line& line : lines) drawLine(plot, line);
        trackPointer(context);
    }
    if (latency)
    {
        std::vector<Line> lines{ { p.process[1], "Latency", FrameValue::Latency } };
        if (whole.input.count) lines.push_back({ p.process[2], "Since the mouse moved", FrameValue::Input });
        if (whole.motion.count) lines.push_back({ p.text, "Motion error", FrameValue::Motion });
        if (lines.size() == 1) lines[0].name += ", ms";
        const Plot plot = beginPlot("latency", lines, nullptr, px(kSmallHeight) + small, std::max(highestOf(whole.latency), whole.input.count ? highestOf(whole.input) : 0));
        for (const Line& line : lines) drawLine(plot, line);
        trackPointer(context);
    }
    const float bottom = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
    drawTimes();
    if (const float natural = ImGui::GetCursorScreenPos().y - start - main - small * (float)(busy + latency); std::abs(natural - natural_) > 0.5f)
    {
        natural_ = natural;
        context.animate();
    }
    drawMarks(context, top, bottom);
    if (gesture_ == Gesture::None)
    {
        const FrameFacts* chosen = focused_ && context.selection().frame ? findFrame(data_->series, *context.selection().frame) : nullptr;
        if (const FrameFacts* f = hovered_ ? at(view_.timeAt(ImGui::GetIO().MousePos.x - left_)) : chosen) drawTooltip(context, *f);
    }
    trace_ = nullptr;
}

void FrameCharts::drawControls()
{
    fps_ = segmented("unit", fps_, { { "Frame time", "How long each frame took, in ms. The slow ones stand out above the rest." },
        { "FPS", "The same as frames per second: 1,000 ms divided by what each frame took. The slow ones drop below the rest." } }) == 1;
    ImGui::SameLine(0, px(12));
    if (iconButton("##out", Icon::Minus, "Zoom out (or the mouse wheel)", !view_.showsAll())) view_.zoom(kButtonZoom, view_.width() / 2.0);
    ImGui::SameLine(0, px(4));
    if (iconButton("##in", Icon::Plus, "Zoom in (or the mouse wheel)")) view_.zoom(1 / kButtonZoom, view_.width() / 2.0);
    ImGui::SameLine(0, px(4));
    if (flatButton("Whole capture", !view_.showsAll())) view_.showAll();
    tooltip("Show everything (or double click)");
    ImGui::SameLine(0, px(12));
    const char* hint = "Click, or arrow keys: choose a frame · Drag: move · Right drag: figures of that range only";
    if (ImGui::CalcTextSize(hint).x <= ImGui::GetContentRegionAvail().x)
    {
        ImGui::AlignTextToFramePadding();
        mutedText(hint);
    }
    else iconButton("##help", Icon::Help, hint);
}

// Draws the title with its legend and the scale, and creates the item that receives the mouse.
FrameCharts::Plot FrameCharts::beginPlot(const char* id, const std::vector<Line>& lines, const CauseTally* slow, float height, double highest, bool fps)
{
    const Palette& p = palette();
    ImGui::Dummy({ 0, px(2) });
    if (lines.size() == 1) coloredText(p.text, lines[0].name);
    else
    {
        for (const Line& line : lines)
        {
            legendItem(line.color, line.name.c_str());
            ImGui::SameLine(0, px(14));
        }
        mutedText("ms");
    }
    if (slow)
    {
        ImGui::SameLine(0, px(16));
        causeLegend(*slow);
    }

    const ImVec2 at{ left_, ImGui::GetCursorScreenPos().y };
    ImGui::SetCursorScreenPos(at);
    // Only the first plot is a Tab stop, because all of them show the same frames.
    const ImGuiButtonFlags keys = std::string_view(id) == "time" ? ImGuiButtonFlags_EnableNav : ImGuiButtonFlags_None;
    ImGui::InvisibleButton(id, { right_ - left_, height }, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | keys);
    const Plot plot{ .top = at.y + px(4), .bottom = at.y + height - px(2), .highest = highest, .fps = fps };
    ImDrawList* list = ImGui::GetWindowDrawList();
    const double step = niceStep(highest, height / px(28));
    for (int i = 0; i * step <= highest; ++i)
    {
        const float y = std::round((float)plot.yOfValue(i * step));
        const std::string label = msText(i * step, digitsFor(step));
        const ImVec2 size = smallSize(label);
        list->AddLine({ left_, y }, { right_, y }, p.grid);
        drawSmall(list, { left_ - px(8) - size.x, y - size.y / 2 }, p.muted, label);
    }
    return plot;
}

std::pair<size_t, size_t> FrameCharts::visible() const
{
    const auto& frames = data_->series.frames;
    const TimeRange shown = view_.visible();
    auto end = [](const FrameFacts& f) { return f.window.t1; };
    auto first = std::ranges::lower_bound(frames, shown.t0, {}, end), last = std::ranges::upper_bound(frames, shown.t1, {}, end);
    // One more frame on each side, because the line continues past the edges.
    if (first != frames.begin()) --first;
    if (last != frames.end()) ++last;
    return { (size_t)(first - frames.begin()), (size_t)(last - frames.begin()) };
}

const FrameBlock* FrameCharts::blockAt(size_t frame, size_t last) const
{
    return frame % FrameBlock::kSize == 0 && frame + FrameBlock::kSize <= last ? &data_->blocks[frame / FrameBlock::kSize] : nullptr;
}

// Each frame is a point at the time when it was presented. When several share a pixel, the line goes from
// the lowest to the highest of them, so that no frame disappears when zoomed out.
void FrameCharts::drawLine(const Plot& plot, const Line& line) const
{
    std::vector<ImVec2> points;
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->PushClipRect({ left_, plot.top - px(4) }, { right_, plot.bottom + px(2) }, true);
    float column = NAN, low = 0, high = 0, last = 0;
    auto closeColumn = [&]
    {
        if (std::isnan(column)) return;
        if (high - low >= 1) points.insert(points.end(), { ImVec2(column, high), ImVec2(column, low) });
        points.push_back({ column, last });
        column = NAN;
    };
    auto closeLine = [&]
    {
        closeColumn();
        if (points.size() == 1) list->AddCircleFilled(points[0], px(1.5f), line.color);
        else if (!points.empty()) list->AddPolyline(points.data(), (int)points.size(), line.color, px(1.5f));
        points.clear();
    };
    auto columnOf = [&](int64_t time) { return std::floor(x(time)) + 0.5f; };
    auto yOf = [&](int64_t value) { return (float)plot.yOf(trace_->ms(value)); };
    auto add = [&](float at, float lowest, float highest, float latest)
    {
        if (at != column) { closeColumn(); column = at; low = lowest; high = highest; }
        low = std::min(low, lowest), high = std::max(high, highest), last = latest;
    };
    const auto [begin, end] = visible();
    const bool sparse = view_.width() > px(9) * (float)(end - begin);
    for (size_t i = begin; i < end;)
    {
        if (const FrameBlock* block = blockAt(i, end); block && block->allCount && columnOf(block->firstEnd) == columnOf(block->lastEnd))
        {
            const FrameBlock::Extent& extent = block->values[(size_t)line.value];
            if (extent.last >= 0)
            {
                // The scale decides which end is higher on screen.
                const auto [above, below] = std::minmax({ yOf(extent.low), yOf(extent.high) });
                add(columnOf(block->lastEnd), above, below, yOf(extent.last));
            }
            i += FrameBlock::kSize;
            continue;
        }
        const FrameFacts& frame = data_->series.frames[i++];
        if (!frame.counts()) { closeLine(); continue; }
        const int64_t value = valueOf(frame, line.value);
        if (value < 0) continue;
        const float at = columnOf(frame.window.t1), y = yOf(value);
        add(at, y, y, y);
        if (sparse) list->AddCircleFilled({ at, y }, px(2.5f), line.color);
    }
    closeLine();
    list->PopClipRect();
}

void FrameCharts::drawTypical(const Plot& plot, double ms) const
{
    if (ms > 0) dashedLine(ImGui::GetWindowDrawList(), left_, right_, std::round((float)plot.yOf(ms)), withAlpha(palette().muted, 0.7f));
}

void FrameCharts::labelTypical(const Plot& plot, double ms) const
{
    if (ms <= 0) return;
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float y = std::round((float)plot.yOf(ms));
    const std::string label = plot.fps ? "median " + fpsText(1000 / ms) : std::format("median {:.1f}", ms);
    const ImVec2 size = smallSize(label);
    // The label goes on the side with fewer frames, since they are rarely much faster than usual.
    const bool above = plot.fps || y + px(8) + size.y > plot.bottom;
    const ImVec2 at{ right_ - size.x - px(4), above ? y - size.y - px(8) : y + px(8) };
    list->AddRectFilled({ at.x - px(4), at.y - px(1) }, { at.x + size.x + px(4), at.y + size.y + px(1) }, withAlpha(palette().surface, 0.85f), px(3));
    drawSmall(list, at, palette().muted, label);
}

void FrameCharts::drawSlow(const Plot& plot) const
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->PushClipRect({ left_ - px(5), plot.top - px(5) }, { right_ + px(5), plot.bottom + px(5) }, true);
    // The worst of the marks that would overlap.
    const FrameFacts* worst = nullptr;
    auto draw = [&]
    {
        if (!worst) return;
        const double ms = trace_->ms(worst->time());
        const ImVec2 at{ x(worst->window.t1), (float)plot.yOf(ms) };
        const auto cause = data_->causes.find(worst->window.frame);
        const ImU32 color = causeColor(cause == data_->causes.end() ? CauseGroup::Unknown : cause->second);
        if (!plot.fps && ms > plot.highest)      // an arrow: it is higher than the plot
            list->AddTriangleFilled({ at.x - px(5), at.y + px(6) }, { at.x + px(5), at.y + px(6) }, { at.x, at.y - px(3) }, color);
        else
        {
            list->AddCircleFilled(at, px(5.5f), p.surface);
            list->AddCircleFilled(at, px(4), color);
        }
        worst = nullptr;
    };
    const auto [begin, end] = visible();
    for (auto slow = std::ranges::lower_bound(data_->slow, begin); slow != data_->slow.end() && *slow < end; ++slow)
    {
        const FrameFacts& frame = data_->series.frames[*slow];
        if (worst && x(frame.window.t1) - x(worst->window.t1) >= px(6)) draw();
        if (!worst || frame.time() > worst->time()) worst = &frame;
    }
    draw();
    list->PopClipRect();
}

// What limited most of the time in each group of pixels. The legend has the total of each one.
void FrameCharts::drawLimits(const FrameStats& stats)
{
    const Palette& p = palette();
    ImGui::Dummy({ 0, px(2) });
    const float line = ImGui::GetCursorScreenPos().x;
    coloredText(p.text, "Limited by");
    for (size_t i = 0; i < stats.limit.shares.size(); ++i)
    {
        const FrameLimit limit = (FrameLimit)((i + 1) % stats.limit.shares.size());     // starts at 1, so that the unclear part goes last
        const double share = stats.limit.shares[(size_t)limit];
        if (share < 0.005) continue;
        const std::string_view name = limit == FrameLimit::Cpu && stats.limit.steadyCpu ? "CPU, or a limiter that keeps it busy" : limitName(limit);
        const std::string label = std::format("{} {:.0f}%", name, 100 * share);
        ImGui::SameLine(0, px(14));
        if (ImGui::GetCursorScreenPos().x + ImGui::CalcTextSize(label.c_str()).x + px(20) > right_) ImGui::SetCursorScreenPos({ line, ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeightWithSpacing() });
        legendItem(limitColor(limit), label.c_str());
    }

    const ImVec2 at{ left_, ImGui::GetCursorScreenPos().y };
    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton("limits", { right_ - left_, px(kLimitHeight) }, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled({ left_, at.y }, { right_, at.y + px(kLimitHeight) }, p.field, px(2));
    list->PushClipRect({ left_, at.y }, { right_, at.y + px(kLimitHeight) }, true);
    const float cell = std::max(1.0f, std::round(px(3)));
    const auto& frames = data_->series.frames;
    const auto [begin, end] = visible();
    float from = begin == end ? left_ : std::max(std::round(x(frames[begin].window.t0)), left_);
    std::array<int64_t, (size_t)FrameLimit::Count> time{};
    auto fill = [&](float to)
    {
        const auto most = std::ranges::max_element(time);
        if (*most > 0) list->AddRectFilled({ from, at.y }, { to, at.y + px(kLimitHeight) }, limitColor((FrameLimit)(most - time.begin())));
        time.fill(0);
        from = to;
    };
    for (size_t i = begin; i < end;)
    {
        if (const FrameBlock* block = blockAt(i, end); block && block->allCount && std::round(x(block->lastEnd)) - from < cell)
        {
            for (size_t limit = 0; limit < time.size(); ++limit) time[limit] += block->limited[limit];
            i += FrameBlock::kSize;
            continue;
        }
        const FrameFacts& frame = frames[i++];
        const float x0 = std::max(std::round(x(frame.window.t0)), left_), x1 = std::round(x(frame.window.t1));
        if (!frame.counts()) { fill(std::max(x0, from)); from = std::max(x1, from); continue; }
        time[(size_t)frame.limit] += frame.time();
        if (x1 - from >= cell) fill(x1);
    }
    list->PopClipRect();
}

void FrameCharts::drawTimes() const
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const double perPixel = trace_->ms((int64_t)(view_.ticksPerPixel() * 1000)) / 1e6;      // seconds
    const double step = niceStep(perPixel * view_.width(), view_.width() / px(90));
    const double first = trace_->ms(view_.visible().t0 - trace_->start) / 1000, last = trace_->ms(view_.visible().t1 - trace_->start) / 1000;
    const float y = at.y - ImGui::GetStyle().ItemSpacing.y + px(3);
    for (double second = std::ceil(first / step) * step; second <= last; second += step)
    {
        const float mark = left_ + (float)((second - first) / perPixel);
        const std::string label = msText(second, digitsFor(step)) + " s";
        const float half = smallSize(label).x / 2;
        list->AddLine({ mark, y - px(3) }, { mark, y }, p.waiting);
        if (mark - half >= left_ - px(kGutter) && mark + half <= right_) drawSmall(list, { mark - half, y + px(1) }, p.muted, label);
    }
    ImGui::Dummy({ 0, px(16) });
}

// Marks the selected range and frame, and the frame under the pointer, across all the charts.
void FrameCharts::drawMarks(const ViewContext& context, float top, float bottom) const
{
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const Selection& s = context.selection();
    list->PushClipRect({ left_, top }, { right_, bottom }, true);
    if (s.range != view_.whole() && !s.range.empty())
    {
        const float x0 = x(s.range.t0), x1 = std::max(x(s.range.t1), x0 + 1);
        list->AddRectFilled({ x0, top }, { x1, bottom }, withAlpha(p.accent, 0.10f));
        for (float edge : { x0, x1 }) list->AddLine({ edge, top }, { edge, bottom }, withAlpha(p.accent, 0.6f));
    }
    auto line = [&](const FrameFacts& f, ImU32 color) { list->AddLine({ x(f.window.t1), top }, { x(f.window.t1), bottom }, color, px(1)); };
    if (s.frame)
        if (const FrameFacts* chosen = findFrame(data_->series, *s.frame)) line(*chosen, p.accent);
    if (hovered_ && gesture_ == Gesture::None)
        if (const FrameFacts* under = at(view_.timeAt(ImGui::GetIO().MousePos.x - left_))) line(*under, withAlpha(p.text, 0.5f));
    list->PopClipRect();
}

const FrameFacts* FrameCharts::at(int64_t time) const
{
    const auto& frames = data_->series.frames;
    auto found = std::ranges::lower_bound(frames, time, {}, [](const FrameFacts& f) { return f.window.t1; });
    // A frame is drawn at its end, so just after it, it is still the closest one.
    if (found != frames.begin() && (found == frames.end() || time - std::prev(found)->window.t1 < found->window.t1 - time)) --found;
    return found == frames.end() ? nullptr : &*found;
}

void FrameCharts::drawTooltip(const ViewContext& context, const FrameFacts& facts) const
{
    const Trace& trace = context.trace();
    const FrameFacts* f = &facts;
    if (!ImGui::BeginTooltip()) return;
    const GameFrame& frame = trace.graphics.frames[f->window.frame];
    text(std::format("Frame at {:.3f} s", trace.ms(f->window.t1 - trace.start) / 1000));
    if (ImGui::BeginTable("facts", 2, ImGuiTableFlags_SizingFixedFit))
    {
        auto row = [](std::string_view name, const std::string& value)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            mutedText(name);
            ImGui::TableNextColumn();
            text(value);
        };
        const double ms = trace.ms(f->time());
        if (fps_) row("FPS", std::format("{:.0f} ({:.2f} ms)", 1000 / ms, ms));
        else row("Frame time", std::format("{:.2f} ms ({:.0f} FPS)", ms, 1000 / ms));
        if (f->window.verdict == FrameVerdict::Slow)
            row("", fps_ ? std::format("Stutter: the ones around it ran at {:.0f} FPS", 1000 / trace.ms(f->window.median)) : std::format("Stutter: the ones around it took {:.2f} ms", trace.ms(f->window.median)));
        else if (f->window.verdict == FrameVerdict::Pause) row("", "Pause: not in the figures");
        else if (f->window.verdict == FrameVerdict::Idle) row("", "Nothing to draw: not in the figures");
        else if (f->window.verdict == FrameVerdict::Away) row("", "Another program was in front: not in the figures");
        if (f->counts() && data_->series.limitsKnown && !data_->series.onDemand) row("Limited by", std::string(limitName(f->limit)));
        if (f->cpuBusy >= 0) row("CPU busy", formatMs(trace.ms(f->cpuBusy)));
        if (f->gpuBusy >= 0) row("GPU busy", (f->gpuAtMost ? "at most " : "") + formatMs(trace.ms(f->gpuBusy)));
        if (std::ranges::count_if(f->gpuTasks, [](int64_t ticks) { return ticks > 0; }) > 1)
            for (size_t task = 0; task < f->gpuTasks.size(); ++task)
                if (f->gpuTasks[task] > 0) row("  " + std::string(taskName((GpuTask)task)), formatMs(trace.ms(f->gpuTasks[task])));
        if (f->latency >= 0) row("Latency", formatMs(trace.ms(f->latency)));
        if (f->input >= 0) row("Since the mouse moved", formatMs(trace.ms(f->input)));
        if (f->motionError >= 0) row("Motion error", formatMs(trace.ms(f->motionError)));
        for (size_t part = 0; part < f->parts.size(); ++part) if (f->parts[part] >= 0) row(partName((GamePart)part), formatMs(trace.ms(f->parts[part])));
        if (frame.dropped) row("Screen", "Never shown: a newer one replaced it");
        if (frame.mode != PresentMode::Unknown) row("Present mode", std::string(modeText(frame.mode)));
        ImGui::EndTable();
    }
    ImGui::EndTooltip();
}

// Call it right after the item that covers a plot. The gestures are the same as in the timeline.
void FrameCharts::trackPointer(ViewContext& context)
{
    const ImGuiIO& io = ImGui::GetIO();
    const float mouse = io.MousePos.x - left_;
    const ImGuiID id = ImGui::GetItemID();
    if (ImGui::IsItemHovered())
    {
        hovered_ = mouse >= 0 && mouse <= right_ - left_;
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        if (io.MouseWheelH != 0) view_.pan(-io.MouseWheelH * kPanShare * view_.width());
        if (io.MouseWheel != 0 && io.KeyShift) view_.pan(-io.MouseWheel * kPanShare * view_.width());
        else if (io.MouseWheel != 0) view_.zoom(std::pow(kWheelZoom, -io.MouseWheel), std::clamp(mouse, 0.0f, (float)view_.width()));
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) view_.showAll();
    }
    // Space and Enter also activate an item, so it checks the mouse buttons.
    if (ImGui::IsItemActivated() && (io.MouseDown[0] || io.MouseDown[1]))
    {
        gesture_ = Gesture::Pressed;
        pressed_ = id;
        pressedRight_ = !io.MouseDown[0];
        anchor_ = view_.timeAt(std::clamp(mouse, 0.0f, (float)view_.width()));
    }
    if (pressed_ != id || gesture_ == Gesture::None) return;
    if (!ImGui::IsItemActive())
    {
        if (gesture_ == Gesture::Pressed && !pressedRight_) click(context);
        // select() ends the changes made with preview(), and leaves a single step in the history.
        if (gesture_ == Gesture::Range) context.select([range = seenRange_](Selection& s) { s.range = range; s.frame.reset(); });
        gesture_ = Gesture::None;
        return;
    }
    if (gesture_ == Gesture::Pressed && ImGui::IsMouseDragPastThreshold(pressedRight_ ? 1 : 0, px(4)))
        gesture_ = pressedRight_ || io.KeyShift ? Gesture::Range : Gesture::Pan;
    if (gesture_ == Gesture::Pan) view_.pan(view_.xOf(anchor_) - mouse);
    if (gesture_ != Gesture::Range) return;
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    const TimeRange whole = view_.whole();
    const int64_t time = std::clamp(view_.timeAt(std::clamp(mouse, 0.0f, (float)view_.width())), whole.t0, whole.t1);
    seenRange_ = { std::min(anchor_, time), std::max(anchor_, time) };
    if (seenRange_.empty()) seenRange_.t1 = seenRange_.t0 + 1;
    context.preview([range = seenRange_](Selection& s) { s.range = range; s.frame.reset(); });
}

// The keys while the chart has the focus: move from frame to frame, and select the visible part as the range.
void FrameCharts::handleKeys(ViewContext& context)
{
    focused_ = focusedByKeys();
    if (!focused_ || ImGui::GetIO().KeyMods) return;
    const ImGuiID id = ImGui::GetItemID();
    // Takes ownership of the arrows, which would otherwise move the focus to another control.
    for (ImGuiKey key : { ImGuiKey_LeftArrow, ImGuiKey_RightArrow }) ImGui::SetKeyOwner(key, id);
    auto pressed = [id](ImGuiKey key) { return ImGui::IsKeyPressed(key, ImGuiInputFlags_Repeat, id); };
    if (ImGui::IsKeyPressed(ImGuiKey_R, false)) context.select([range = view_.visible()](Selection& s) { s.range = range; });
    const auto& frames = data_->series.frames;
    const ptrdiff_t step = (ptrdiff_t)pressed(ImGuiKey_RightArrow) - (ptrdiff_t)pressed(ImGuiKey_LeftArrow);
    if (!step || frames.empty()) return;
    const auto& chosen = context.selection().frame;
    const FrameFacts* now = chosen ? findFrame(data_->series, *chosen) : nullptr;
    // If no frame is selected, it starts with the first visible one.
    const ptrdiff_t next = now ? now - frames.data() + step : (ptrdiff_t)visible().first;
    select(context, frames[(size_t)std::clamp<ptrdiff_t>(next, 0, (ptrdiff_t)frames.size() - 1)]);
}

void FrameCharts::click(const ViewContext& context) const
{
    if (const FrameFacts* frame = at(anchor_)) select(context, *frame);
}

void FrameCharts::select(const ViewContext& context, const FrameFacts& frame) const
{
    context.select([index = frame.window.frame, process = data_->series.process](Selection& s) {
        s.frame = index;
        s.process = process;
        s.thread.reset();
    });
}

// Starts with the part of the capture that has frames, because the game may have been open only for a while.
void FrameCharts::showFrames()
{
    constexpr double kPart = 0.7, kShare = 0.96;
    known_ = data_->series.process;
    const auto& frames = data_->series.frames;
    const TimeRange extent = frames.empty() ? view_.whole() : TimeRange{ frames.front().window.t0, frames.back().window.t1 };
    if ((double)extent.length() < kPart * (double)view_.whole().length()) view_.show(extent, kShare);
    else view_.showAll();
}

// Scrolls to a frame that was selected in another view.
void FrameCharts::reveal(const ViewContext& context)
{
    const auto& frame = context.selection().frame;
    if (frame == lastFrame_) return;
    lastFrame_ = frame;
    if (!frame) return;
    const FrameFacts* chosen = findFrame(data_->series, *frame);
    if (!chosen) return;
    const double at = view_.xOf(chosen->window.t1);
    if (at < 0 || at > view_.width()) view_.pan(at - view_.width() / 2.0);
}

void drawDistribution(const Distribution& d, size_t frames, float height)
{
    const Palette& p = palette();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, x0 = at.x, x1 = at.x + width, labels = px(16);
    ImGui::InvisibleButton("distribution", { std::max(width, 1.0f), height });
    if (d.counts.empty() || width < px(80)) return;
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float top = at.y + labels, bottom = at.y + height - labels, bar = (x1 - x0) / (float)d.counts.size();
    const size_t tallest = (size_t)(std::ranges::max_element(d.counts) - d.counts.begin()), most = std::max<size_t>(d.counts[tallest], 1);
    list->AddLine({ x0, bottom }, { x1, bottom }, p.grid);

    const float mouse = ImGui::GetIO().MousePos.x;
    const size_t under = ImGui::IsItemHovered() && mouse >= x0 && mouse < x1 ? (size_t)((mouse - x0) / bar) : SIZE_MAX;
    const float gap = bar >= px(4) ? px(1) : 0;
    for (size_t i = 0; i < d.counts.size(); ++i)
    {
        if (!d.counts[i]) continue;
        // Even a single frame must be visible.
        const float tall = std::max((float)d.counts[i] / (float)most * (bottom - top), px(3)), from = x0 + bar * (float)i;
        list->AddRectFilled({ from, bottom - tall }, { from + bar - gap, bottom }, i == under ? p.text : withAlpha(p.text, 0.6f), std::min(px(2), bar / 3), ImDrawFlags_RoundTop);
    }
    // The value of the tallest bar gives the scale for the others.
    const std::string share = std::format("{:.0f}%", 100 * (double)d.counts[tallest] / (double)std::max<size_t>(frames, 1));
    const float wide = smallSize(share).x;
    drawSmall(list, { std::clamp(x0 + bar * ((float)tallest + 0.5f) - wide / 2, x0, x1 - wide), at.y - px(2) }, p.text, share);
    const double range = d.step * (double)d.counts.size(), step = niceStep(range, width / px(60));
    for (double ms = std::ceil(d.from / step - 1e-9) * step; ms <= d.from + range; ms += step)
    {
        const std::string label = msText(ms, digitsFor(step));
        const float x = x0 + (float)((ms - d.from) / range) * (x1 - x0), half = smallSize(label).x / 2;
        if (x - half >= x0 && x + half <= x1) drawSmall(list, { x - half, bottom + px(2) }, p.muted, label);
    }
    if (under >= d.counts.size()) return;
    const double from = d.from + d.step * (double)under;
    const int digits = digitsFor(d.step);
    tooltip(std::format("From {} to {} ms: {} {} ({})", msText(from, digits), msText(from + d.step, digits), formatCount(d.counts[under]), d.counts[under] == 1 ? "frame" : "frames",
        formatPercent((double)d.counts[under], (double)frames)));
}
}

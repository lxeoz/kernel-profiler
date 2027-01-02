#include "gui/views/timeline_view.h"
#include "analysis/cause_evidence.h"
#include "analysis/cpu_layout.h"
#include "gui/views/timeline_frames.h"
#include "gui/views/timeline_text.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui::timeline
{
namespace
{
constexpr float kGroupIndent = 18;          // px at 96 DPI, for the rows under the name of a group

// "GPU 2"; empty if there is only one.
std::string cardName(const Trace& trace, uint64_t adapter)
{
    std::vector<uint64_t> adapters;
    for (const GpuEngine& engine : trace.graphics.engines)
        if (!std::ranges::contains(adapters, engine.adapter)) adapters.push_back(engine.adapter);
    const auto found = std::ranges::find(adapters, adapter);
    return adapters.size() > 1 && found != adapters.end() ? "GPU " + std::to_string(found - adapters.begin() + 1) : "";
}
}

ImU32 TimelineView::plotColor(RowKind kind) const
{
    const Palette& p = palette();
    switch (kind)
    {
    case RowKind::ProgramMemory: return processColors_[process_->process];
    case RowKind::VideoMemory: case RowKind::CardSpeed: case RowKind::CardPower: return p.gpu;
    case RowKind::MovedOut: return p.warning;
    default: return p.otherProcess;                 // rows about the whole PC
    }
}

ImU32 TimelineView::runColor(const Trace& trace, uint32_t run) const
{
    const uint32_t thread = trace.schedule.runs[run].thread;
    if (thread >= trace.threads.size()) return palette().waiting;
    const uint32_t process = trace.threads[thread].process;
    // Only dims the other threads of the same process, because the other processes are already dimmed.
    const bool sibling = brightThread_ && *brightThread_ != thread && trace.threads[*brightThread_].process == process;
    return sibling ? mix(processColors_[process], palette().surface, 0.45f) : processColors_[process];
}

void TimelineView::writeLabel(std::string_view label, std::string_view detail, float x, Band band, ImU32 color, bool strong)
{
    ImDrawList* list = painter_.list();
    ImGui::PushFont(strong ? fonts().strong : fonts().body, 14);
    const float y = std::floor(band.y + (band.height - ImGui::GetFontSize()) / 2);
    float right = layout_.left - px(8);
    if (!detail.empty())
    {
        const ImVec2 size = ImGui::CalcTextSize(detail.data(), detail.data() + detail.size());
        // The name is more important, so the detail is only shown if there is space for it.
        if (size.x < (right - x) * 0.45f)
        {
            list->AddText({ right - size.x, y }, palette().muted, detail.data(), detail.data() + detail.size());
            right -= size.x + px(8);
        }
    }
    clippedText(list, { x, y }, right - x, color, label);
    ImGui::PopFont();
}

void TimelineView::paintHeader(const Trace& trace, const Row& row, Band band)
{
    ImDrawList* list = painter_.list();
    const Palette& p = palette();
    const float right = layout_.right, middle = std::floor(band.y + band.height / 2);
    // Aligned with the texts above it.
    list->AddRectFilled({ layout_.origin.x, band.y }, { right, band.y + band.height }, p.field);
    float x = layout_.origin.x;
    drawArrow(list, { x + px(9), middle }, !options_.collapsed[(size_t)row.group], p.muted);
    x += px(kGroupIndent);

    std::string title;
    switch (row.group)
    {
    case Group::Gpu: title = "GPU"; break;
    case Group::Memory: title = "Memory"; break;
    case Group::Storage: title = "Disk"; break;
    case Group::Network: title = "Received from the network"; break;
    case Group::Sound: title = "Sound"; break;
    case Group::Cpus: title = "CPUs"; break;
    case Group::Threads: title = "Threads of " + processTitle(trace, process_->process); break;
    case Group::Involved: title = "Threads of other processes on the path of this frame"; break;
    case Group::Count: break;
    }
    ImGui::PushFont(fonts().strong, 14);
    list->AddText({ x, std::floor(band.y + (band.height - ImGui::GetFontSize()) / 2) }, p.text, title.data(), title.data() + title.size());
    x = std::max(x + ImGui::CalcTextSize(title.c_str()).x + px(24), layout_.left);
    ImGui::PopFont();

    // The legend goes next to where the colors are used. An item that does not fit is left out completely.
    auto item = [&](ImU32 color, const std::string& label, float height) {
        const float side = std::round(px(8)), size = spanFontSize();
        const ImVec2 extent = fonts().body->CalcTextSizeA(size, FLT_MAX, 0, label.data(), label.data() + label.size());
        if (x + side + px(6) + extent.x > right - px(8)) { x = right; return; }
        const float bottom = middle + std::round(side / 2);
        list->AddRectFilled({ x, bottom - std::round(side * height) }, { x + side, bottom }, color);
        list->AddText(fonts().body, size, { x + side + px(6), std::floor(band.y + (band.height - extent.y) / 2) }, p.muted, label.data(), label.data() + label.size());
        x += side + px(6) + extent.x + px(18);
    };
    if (row.group == Group::Threads || row.group == Group::Involved)
    {
        item(p.running, "Running", 1);
        item(p.ready, "Ready, without a CPU", 0.7f);
        item(p.waiting, "Waiting", 0.2f);
        if (std::ranges::any_of(rows_.rows(), [&](const Row& r) { return r.group == row.group && r.pipelines; })) item(p.gpu, "Creating pipelines, which compiles shaders (top edge)", 0.4f);
    }
    if (row.group == Group::Memory) item(p.warning, "Over the limit (the line)", 1);
    if (row.group != Group::Cpus && row.group != Group::Gpu) return;
    if (row.group == Group::Cpus) item(p.interrupt, "Interrupts (top edge)", 0.4f);
    std::array<uint32_t, std::size(Palette{}.process)> bySlot;
    bySlot.fill(kNoIndex);
    for (uint32_t i = 0; i < system_->slots.size(); ++i)
        if (system_->slots[i] < bySlot.size()) bySlot[system_->slots[i]] = i;
    for (uint32_t process : bySlot)
        if (process != kNoIndex) item(processColors_[process], processTitle(trace, process), 1);
    item(mix(p.otherProcess, p.surface, 0.25f), "Others", 1);
}

void TimelineView::paintLabel(ViewContext& context, const Row& row, Band band)
{
    const Trace& trace = context.trace();
    const Selection& selection = context.selection();
    const Palette& p = palette();
    const bool selected = (row.kind == RowKind::Cpu && selection.cpu == row.index) || (row.kind == RowKind::Thread && selection.thread == row.index);
    if (selected)
    {
        painter_.list()->AddRectFilled({ layout_.origin.x, band.y }, { layout_.left - 1, band.y + band.height }, withAlpha(p.accent, 0.28f));
        painter_.list()->AddRectFilled({ layout_.left, band.y }, { layout_.right, band.y + band.height }, withAlpha(p.accent, 0.08f));
    }
    const float x = layout_.origin.x + px(kGroupIndent);
    switch (row.kind)
    {
    case RowKind::Engine:
    {
        const std::vector<GpuEngine>& engines = trace.graphics.engines;
        const GpuEngine& engine = engines[row.index];
        // A card can have several engines of the same type.
        const std::string number = std::to_string(engine.node), card = cardName(trace, engine.adapter);
        writeLabel(engine.name.empty() ? "Engine " + number : engine.name, !card.empty() ? card : engine.name.empty() ? "" : "engine " + number, x, band, p.text);
        break;
    }
    case RowKind::Disk: writeLabel("Reads and writes", {}, x, band, p.text); break;
    case RowKind::Faults: writeLabel("Memory from disk", {}, x, band, p.text); break;
    case RowKind::Received: writeLabel(processName(trace, process_->process), {}, x, band, p.text); break;
    case RowKind::OthersReceived: writeLabel("Other programs", {}, x, band, p.text); break;
    case RowKind::Cpu:
    {
        const CpuLabel label = cpuLabel(trace, row.index);
        writeLabel(label.name, label.detail, x, band, p.text);
        break;
    }
    case RowKind::Thread:
    {
        const Thread& thread = trace.threads[row.index];
        const std::string detail = row.presents ? "presents" : row.group == Group::Involved ? processName(trace, thread.process) : thread.name.empty() ? "" : std::to_string(thread.tid);
        writeLabel(threadName(trace, row.index), detail, x, band, p.text);
        break;
    }
    case RowKind::Memory: writeLabel("All programs", "of " + sizeText(row.top), x, band, p.text); break;
    case RowKind::ProgramMemory: writeLabel(processName(trace, process_->process), "most " + sizeText(row.top), x, band, p.text); break;
    case RowKind::VideoMemory: writeLabel("Video memory", "of " + sizeText(row.top), x, band, p.text); break;
    case RowKind::MovedOut: writeLabel("Did not fit in it", "most " + sizeText(row.top), x, band, p.text); break;
    case RowKind::Speed: writeLabel("Speed", "most " + speedText(trace, row.top), x, band, p.text); break;
    case RowKind::Parked: writeLabel("CPUs set aside", std::format("of {}", row.top), x, band, p.text); break;
    case RowKind::Limits: writeLabel("Held back", {}, x, band, p.text); break;
    case RowKind::SoundCuts: writeLabel("Cuts", system_->cuts.empty() ? "none" : "", x, band, p.text); break;
    case RowKind::CardSpeed: writeLabel(system_->cards.size() > 1 ? "Speed, " + cardName(trace, system_->cards[row.index].adapter) : "Speed", "of " + mhzText(row.top), x, band, p.text); break;
    case RowKind::CardPower: writeLabel(system_->cards.size() > 1 ? "Power, " + cardName(trace, system_->cards[row.index].adapter) : "Power", std::format("most {}%", row.plot->extremes().most), x, band, p.text); break;
    case RowKind::Header: case RowKind::More: break;
    }
}

void TimelineView::paintRow(ViewContext& context, const Row& row, Band band)
{
    const Trace& trace = context.trace();
    const Palette& p = palette();
    using Texts = std::array<std::string, 3>;
    auto paint = [&](const LaneColor& color, auto label) { painter_.lane(lanes_.get(*row.lane, view_, look_, color), band, color, label); };
    // A strip along the top of the lane. A dark edge separates it from what is below, whatever the color.
    auto paintEdge = [&](const LaneIndex& lane, float height, ImU32 color, bool separate) {
        const VisibleLane& own = lanes_.get(lane, view_, 1, [&](uint32_t) { return color; });
        if (separate)
            for (const LaneSpan& s : own.bars)
                painter_.list()->AddRectFilled({ std::max(painter_.x(s.t0), layout_.left), band.y }, { std::min(painter_.x(s.t1), layout_.right), band.y + height + 1 }, p.surface);
        painter_.strip(own, { band.y, height }, band.height, color);
    };
    switch (row.kind)
    {
    case RowKind::Engine:
        paint([&](uint32_t item) { return processColors_[trace.graphics.packets[item].process]; },
            [&](const LaneSpan& s) { return Texts{ processName(trace, trace.graphics.packets[s.item].process) }; });
        break;
    case RowKind::Disk:
    case RowKind::Faults:
        paint([&](uint32_t) { return p.disk; }, [&](const LaneSpan& s) {
            const IoOperation& io = trace.schedule.io[s.item];
            const std::string kind = io.kind == IoKind::Read ? "read" : io.kind == IoKind::Write ? "write" : io.kind == IoKind::Flush ? "flush" : "page fault";
            const std::string file = fileName(trace, io.file), what = file.empty() ? kind : kind + " " + file;
            return Texts{ io.thread < trace.threads.size() ? processName(trace, trace.threads[io.thread].process) + ": " + what : what, what, kind };
        });
        break;
    case RowKind::Received:
    case RowKind::OthersReceived:
    {
        const bool others = row.kind == RowKind::OthersReceived;
        const std::vector<TrafficBurst>& bursts = others ? process_->othersReceived : process_->received;
        paint([&](uint32_t) { return others ? p.otherProcess : p.process[1]; }, [&](const LaneSpan& s) {
            const TrafficBurst& burst = bursts[s.item];
            const std::string rate = rateText((double)burst.bytes / std::max(trace.ms(burst.t1 - burst.t0) / 1000, 0.001));
            return Texts{ others ? processName(trace, burst.process) + " " + rate : rate, rate };
        });
        break;
    }
    case RowKind::Cpu:
    {
        paint([&](uint32_t item) { return runColor(trace, item); }, [&](const LaneSpan& s) {
            const uint32_t thread = trace.schedule.runs[s.item].thread;
            if (thread >= trace.threads.size()) return Texts{};
            const std::string process = processName(trace, trace.threads[thread].process);
            return Texts{ process + " · " + threadName(trace, thread), process };
        });
        float height = std::round(band.height * 0.3f);
        const auto& depths = system_->interrupts[row.index];
        for (size_t i = 0; i < depths.size(); ++i)
        {
            paintEdge(depths[i], height, i ? mix(p.interrupt, p.text, 0.35f) : p.interrupt, !i);
            height = std::max(std::round(px(2)), std::round(height * 0.6f));
        }
        break;
    }
    case RowKind::Thread:
        paint([&](uint32_t) { return p.running; }, [&](const LaneSpan& s) {
            if (s.state == LaneState::Active)
            {
                const std::string cpu = "CPU " + std::to_string(trace.schedule.runs[s.item].cpu);
                return Texts{ cpu + " · " + formatDuration(trace, s.t1 - s.t0), cpu };
            }
            if (s.state == LaneState::Ready) return Texts{ "ready" };
            const Run& next = trace.schedule.runs[s.item];
            const uint32_t before = next.t0 >= s.t1 ? previousRun(trace, s.item) : s.item;
            if (before == kNoIndex || trace.schedule.runs[before].end != RunEnd::Waiting) return Texts{};
            return Texts{ "waiting for " + std::string(waitText(trace.schedule.runs[before].waitReason)), "waiting" };
        });
        if (row.pipelines) paintEdge(*row.pipelines, std::round(band.height * 0.3f), p.gpu, true);
        break;
    case RowKind::Limits:
        paint([&](uint32_t) { return p.warning; }, [&](const LaneSpan& s) {
            const LimitSpan& limit = system_->processor.limits[s.item];
            const std::string percent = std::format("to {}%", limit.percent);
            return Texts{ std::format("{} {}", limit.reason == SystemTrouble::Heat ? "to cool down," : "by the firmware,", percent), percent };
        });
        break;
    case RowKind::SoundCuts:
        paint([&](uint32_t) { return p.warning; }, [&](const LaneSpan& s) {
            const AudioGap& gap = trace.audio.gaps[s.item];
            return Texts{ gap.kind == AudioGapKind::MixerLate ? "Windows" : gap.process < trace.processes.size() ? processName(trace, gap.process) : "a program" };
        });
        break;
    case RowKind::Header: case RowKind::More: break;
    default: painter_.plot(*row.plot, row.limit, row.top, band, plotColor(row.kind), p.warning); break;
    }
}

void TimelineView::paintLanes(ViewContext& context)
{
    const Trace& trace = context.trace();
    const Palette& p = palette();
    ImDrawList* list = ImGui::GetWindowDrawList();
    painter_.begin(list, layout_.left, view_);
    const float top = layout_.lanes.y, bottom = top + layout_.lanes.height;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const Row* under = hovered_ == Place::Lanes ? rows_.at(mouse.y - layout_.rowsTop) : nullptr;

    paintGrid(painter_, rulerTicks(trace, view_), layout_.lanes);
    for (const Row& row : rows_.rows())
    {
        const Band band{ layout_.rowsTop + row.y, row.height };
        if (band.y + band.height < top) continue;
        if (band.y > bottom) break;
        if (row.kind == RowKind::Header) continue;      // drawn later, over the time marks
        if (&row == under) list->AddRectFilled({ layout_.origin.x, band.y }, { layout_.right, band.y + band.height }, IM_COL32(255, 255, 255, 8));
        if (row.kind == RowKind::More)
        {
            const std::string label = options_.allThreads ? std::string("Hide quiet threads") : std::format("{} quiet threads…", row.index);
            writeLabel(label, {}, layout_.origin.x + px(kGroupIndent), band, &row == under ? p.text : p.accent);
            continue;
        }
        paintLabel(context, row, band);
        list->PushClipRect({ layout_.left, top }, { layout_.right, bottom }, true);
        paintRow(context, row, band);
        list->PopClipRect();
    }

    list->PushClipRect({ layout_.left, top }, { layout_.right, bottom }, true);
    if (const FrameWindow* window = selectedWindow()) paintWindow(painter_, *window, layout_.lanes);
    paintPathOnLanes(painter_, trace, rows_, layout_.rowsTop, path_);
    paintMarks(painter_, system_->events, layout_.lanes);
    if (context.selection().range != view_.whole()) paintRange(painter_, context.selection().range, layout_.lanes);

    const bool pointing = hit_.kind == HitKind::Run || (hit_.kind == HitKind::Gap && hit_.item != kNoIndex);
    if (run_ != kNoIndex)
    {
        const Run& run = trace.schedule.runs[run_];
        paintWake(painter_, trace, rows_, layout_.rowsTop, run_, runOnCpu_, true);
        for (const Row* row : { rows_.thread(run.thread), rows_.cpu(run.cpu) })
            if (row) painter_.outline(run.t0, run.t1, { layout_.rowsTop + row->y, row->height }, p.text, std::round(px(2)));
    }
    if (pointing && hit_.item != run_) paintWake(painter_, trace, rows_, layout_.rowsTop, hit_.item, hit_.row->kind == RowKind::Cpu, false);
    if (hit_.row && hit_.row->lane && hit_.span.t1 >= hit_.span.t0) painter_.outline(hit_.span.t0, hit_.span.t1, hit_.band, withAlpha(p.text, 0.8f), 1);
    list->PopClipRect();
    list->AddRectFilled({ layout_.left - 1, top }, { layout_.left, bottom }, p.grid);
    for (const Row& row : rows_.rows())
        if (row.kind == RowKind::Header && layout_.rowsTop + row.y < bottom && layout_.rowsTop + row.y + row.height > top)
            paintHeader(trace, row, { layout_.rowsTop + row.y, row.height });
}

void TimelineView::paintPinned(ViewContext& context)
{
    const Trace& trace = context.trace();
    const Palette& p = palette();
    const Layout& l = layout_;
    ImDrawList* list = ImGui::GetWindowDrawList();
    painter_.begin(list, l.left, view_);

    paintOverview(list, { l.left, l.overview.y }, { l.right - l.left, l.overview.height }, trace, *system_, strip_, causes_, view_, context.selection().range);
    writeLabel("Whole capture", {}, l.origin.x, l.overview, p.muted);

    const RulerTicks ticks = rulerTicks(trace, view_);
    const Band all{ l.ruler.y, l.lanes.y - l.ruler.y };
    list->PushClipRect({ l.left, all.y }, { l.right, all.y + all.height }, true);
    // The figures of the scale that these two labels would partly cover are left out.
    const std::optional<RulerLabel> rangeLabel = labelOfRange(trace, context.selection().range), pointerLabel = labelOfPointer(trace);
    std::vector<std::pair<float, float>> covered;
    for (const auto& label : { rangeLabel, pointerLabel })
        if (label) covered.emplace_back(label->x0, label->x1);
    paintRuler(painter_, trace, ticks, l.ruler, covered);
    paintFlags(painter_, system_->events, l.ruler);
    if (strip_)
    {
        paintGrid(painter_, ticks, { l.frames.y, l.lanes.y - l.frames.y });
        const TimeRange visible = view_.visible();
        strip_->lane.query({ visible.t0, visible.t1 }, view_.ticksPerPixel(), frames_);
        paintFrames(painter_, trace, *strip_, frames_, l.frames, causes_, selectedFrame_,
            hit_.kind == HitKind::Frame ? std::optional(hit_.item) : std::nullopt);
        if (path_.chain) paintPath(painter_, trace, path_, context.names(), l.path, hit_.kind == HitKind::Segment ? hit_.item : kNoIndex);
        else
        {
            const std::string text = !selectedFrame_ ? "Click a frame to see where its time went" : "Following the frame…";
            painter_.write(std::span(&text, 1), l.left, l.right, l.path, p.muted);
        }
        paintMarks(painter_, system_->events, { l.frames.y, l.lanes.y - l.frames.y });
        if (const FrameWindow* window = selectedWindow()) paintWindow(painter_, *window, { l.frames.y, l.lanes.y - l.frames.y });
    }
    if (context.selection().range != view_.whole())
    {
        const TimeRange range = context.selection().range;
        paintRange(painter_, range, { l.frames.y, l.lanes.y - l.frames.y });
        const float x0 = std::clamp(painter_.x(range.t0), l.left, l.right), x1 = std::clamp(painter_.x(range.t1), l.left, l.right);
        list->AddRectFilled({ x0, l.ruler.y }, { std::max(x1, x0 + 1), l.ruler.y + l.ruler.height }, withAlpha(p.accent, 0.3f));
        if (rangeLabel)
        {
            const Band label{ l.ruler.y + px(1), std::round(px(17)) };
            list->AddRectFilled({ rangeLabel->x0, label.y }, { rangeLabel->x1, label.y + label.height }, mix(p.surface, p.accent, 0.45f), px(3));
            painter_.write(std::span(&rangeLabel->text, 1), rangeLabel->x0, rangeLabel->x1 + px(4), label, p.text);
        }
    }
    list->PopClipRect();

    if (strip_)
    {
        // Two lines: what it measures, and for which program. The scale goes next to the plot.
        const float line = std::round(px(18)), x = l.origin.x;
        writeLabel("Frame time", {}, x, { l.frames.y, line }, p.text);
        writeLabel(processName(trace, strip_->process), {}, x, { l.frames.y + line, line }, p.muted);
        if (l.frames.height >= line * 3)
        {
            const std::string usual = "usual " + formatDuration(trace, strip_->typical), most = formatDuration(trace, strip_->ceiling);
            writeLabel(usual, "top " + most, x, { l.frames.y + l.frames.height - line, line }, p.muted);
        }
        const bool explained = path_.slow && !path_.slow->causes.empty();
        writeLabel(explained ? "Why it was slow" : "Path of the frame", {}, x, l.path, p.text);
    }
    list->AddRectFilled({ l.left - 1, l.ruler.y }, { l.left, l.lanes.y }, p.grid);
}

std::optional<TimelineView::RulerLabel> TimelineView::labelOfRange(const Trace& trace, TimeRange range) const
{
    if (range == view_.whole()) return {};
    const float x0 = std::clamp(painter_.x(range.t0), layout_.left, layout_.right), x1 = std::clamp(painter_.x(range.t1), layout_.left, layout_.right);
    RulerLabel label{ .text = formatDuration(trace, range.length()) };
    const float width = fonts().body->CalcTextSizeA(spanFontSize(), FLT_MAX, 0, label.text.c_str()).x + px(12);
    if (x1 - x0 < width) return {};
    label.x0 = std::round((x0 + x1 - width) / 2);
    label.x1 = label.x0 + width;
    return label;
}

std::optional<TimelineView::RulerLabel> TimelineView::labelOfPointer(const Trace& trace) const
{
    const float x = ImGui::GetIO().MousePos.x;
    if (hovered_ == Place::None || x < layout_.left || x >= layout_.right || gesture_ == Gesture::Pan) return {};
    RulerTicks ticks = rulerTicks(trace, view_);
    ++ticks.decimals;
    RulerLabel label{ .text = rulerTime(trace, ticks, view_.timeAt(x - layout_.left)) };
    const float width = fonts().body->CalcTextSizeA(spanFontSize(), FLT_MAX, 0, label.text.c_str()).x + px(10);
    label.x0 = std::clamp(std::floor(x - width / 2), layout_.left, std::max(layout_.left, layout_.right - width));
    label.x1 = label.x0 + width;
    return label;
}

// A vertical line through every lane, since all of them share the time axis.
void TimelineView::paintCursor(const Trace& trace)
{
    const std::optional<RulerLabel> label = labelOfPointer(trace);
    if (!label) return;
    ImDrawList* list = ImGui::GetForegroundDrawList(ImGui::GetWindowViewport());
    const float at = std::floor(ImGui::GetIO().MousePos.x), top = layout_.ruler.y, bottom = layout_.lanes.y + layout_.lanes.height;
    list->PushClipRect({ layout_.left, top }, { layout_.right, bottom });
    list->AddRectFilled({ at, top }, { at + 1, bottom }, withAlpha(palette().text, 0.28f));
    list->AddRectFilled({ label->x0, top }, { label->x1, top + std::round(px(19)) }, palette().text, px(3));
    list->AddText(fonts().body, spanFontSize(), { label->x0 + px(5), top + px(1) }, palette().surface, label->text.data(), label->text.data() + label->text.size());
    list->PopClipRect();
}

void TimelineView::drawLabelTooltip(const Trace& trace, const Row& row)
{
    const TimeRange visible = view_.visible();
    if (row.plot)
    {
        struct About { const char* title; const char* help; };
        const About about = row.kind == RowKind::Memory ? About{ "Memory in use in the whole PC", "The line is where Windows starts taking memory away from the programs that are using it." }
            : row.kind == RowKind::ProgramMemory ? About{ "Memory in use by the program", "How much of it is in memory now. What it was promised can be more." }
            : row.kind == RowKind::VideoMemory ? About{ "Video memory in use by the program", "The line is how much Windows lets it keep in the graphics card. It changes with what other programs need." }
            : row.kind == RowKind::MovedOut ? About{ "Video memory that did not fit", "It was moved to normal memory, which is much slower for the graphics card." }
            : row.kind == RowKind::Speed ? About{ "Speed of the processor", "The real one while it was working, on average for all the CPUs. Windows measures it every few milliseconds, or every few seconds with some power plans." }
            : row.kind == RowKind::CardSpeed ? About{ "Speed of the graphics card", "The real one, asked for twice per second. With little to do it goes slower to save power, and that is as it should be." }
            : row.kind == RowKind::CardPower ? About{ "Power of the graphics card", "How much of what it is made for it was using, every two seconds. Near 100% it cannot go any faster: its own limit holds its clock back." }
            : About{ "CPUs set aside", "By Windows, to save power (parked CPUs). They take a moment to get back to work." };
        if (!ImGui::BeginTooltip()) return;
        heading(about.title);
        if (const auto values = row.plot->within(visible.t0, visible.t1))
        {
            auto write = [&](uint64_t value) { return row.kind == RowKind::Speed ? speedText(trace, value) : row.kind == RowKind::Parked ? std::to_string(value) : row.kind == RowKind::CardSpeed ? mhzText(value) : row.kind == RowKind::CardPower ? std::format("{}%", value) : sizeText(value); };
            const std::string least = write(values->least), most = write(values->most);
            text(least == most ? "In view: " + most : std::format("In view: from {} to {}", least, most));
        }
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(360));
        mutedText(about.help);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
        return;
    }
    if (row.kind != RowKind::Thread && row.kind != RowKind::Cpu) return;
    const LaneStats stats = row.lane->stats({ visible.t0, visible.t1 });
    const double length = (double)std::max<int64_t>(visible.length(), 1);
    if (!ImGui::BeginTooltip()) return;
    heading(row.kind == RowKind::Cpu ? "CPU " + std::to_string(row.index) : threadTitle(trace, row.index));
    if (row.kind == RowKind::Cpu)
        if (const std::string what = cpuText(trace, row.index); !what.empty()) mutedText(what);
    mutedText("In view:");
    text(std::format("{} {} ({})", row.kind == RowKind::Cpu ? "Busy" : "Running", formatDuration(trace, stats.active), formatPercent((double)stats.active, length)));
    if (row.kind == RowKind::Cpu && row.index < system_->processor.cpus.size())
        if (const auto speed = system_->processor.cpus[row.index].within(visible.t0, visible.t1))
            text(speed->least == speed->most ? "At " + speedText(trace, row.index, speed->most) : std::format("From {} to {}", speedText(trace, row.index, speed->least), speedText(trace, row.index, speed->most)));
    if (row.kind == RowKind::Thread) text(std::format("Ready, without a CPU, {} ({})", formatDuration(trace, stats.ready), formatPercent((double)stats.ready, length)));
    if (row.kind == RowKind::Thread) describePriorities(trace, row.index);
    ImGui::EndTooltip();
}

void TimelineView::drawTooltip(ViewContext& context)
{
    if (gesture_ == Gesture::Pan || gesture_ == Gesture::Range || hovered_ == Place::None) return;
    const Trace& trace = context.trace();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (hovered_ == Place::Lanes && mouse.x < layout_.left)
    {
        if (const Row* row = rows_.at(mouse.y - layout_.rowsTop)) drawLabelTooltip(trace, *row);
        return;
    }
    if (hovered_ == Place::Ruler && mouse.x >= layout_.left)
    {
        constexpr size_t kMostTold = 8;
        const std::span<const PcEvent> events = eventsAt(view_, system_->events, mouse.x - layout_.left);
        if (events.empty() || !ImGui::BeginTooltip()) return;
        for (const PcEvent& event : events.first(std::min(kMostTold, events.size()))) text(formatTime(trace, event.time) + "  " + pcEventText(trace, event));
        if (events.size() > kMostTold) mutedText(std::format("And {} more", events.size() - kMostTold));
        ImGui::EndTooltip();
        return;
    }
    if (hit_.kind == HitKind::None || !ImGui::BeginTooltip()) return;
    const TooltipContext c{ trace, context.names(), *system_ };
    const int64_t time = view_.timeAt(mouse.x - layout_.left);
    auto group = [&](Content content) { if (hit_.span.count > 1) describeGroup(c, hit_.span, content); };
    switch (hit_.kind)
    {
    case HitKind::Frame:
    {
        const FrameWindow& window = strip_->windows[hit_.item];
        group(Content::Frames);
        describeFrame(c, window, path_.slow && path_.slow->window.frame == window.frame ? path_.slow : nullptr);
        break;
    }
    case HitKind::Segment: describeSegment(c, path_.chain->segments[hit_.item], path_.culprits[hit_.item]); break;
    case HitKind::Run: group(Content::Runs); describeRun(c, hit_.item); break;
    case HitKind::Gap: describeGap(c, { hit_.span.t0, hit_.span.t1, hit_.item, hit_.span.state }, time); break;
    case HitKind::Interrupt: group(Content::Interrupts); describeInterrupt(c, hit_.item); break;
    case HitKind::Packet: group(Content::Packets); describePacket(c, hit_.item); break;
    case HitKind::Io: group(Content::Operations); describeIo(c, hit_.item); break;
    case HitKind::Burst: describeBurst(c, (hit_.row->kind == RowKind::Received ? process_->received : process_->othersReceived)[hit_.item], hit_.row->kind == RowKind::OthersReceived); break;
    case HitKind::Limit: describeProcessor(c, time); break;
    case HitKind::SoundCut: describeSoundCut(c, trace.audio.gaps[hit_.item]); break;
    case HitKind::Pipeline: describePipeline(c, trace.pipelines.builds[hit_.item], hit_.span.count); break;
    case HitKind::Plot:
        switch (hit_.row->kind)
        {
        case RowKind::Memory: describeMemory(c, time); break;
        case RowKind::ProgramMemory: describeProgramMemory(c, *process_, time); break;
        case RowKind::VideoMemory:
        case RowKind::MovedOut: describeVideoMemory(c, process_->process, process_->video[hit_.item], time); break;
        case RowKind::CardSpeed:
        case RowKind::CardPower: describeCard(trace, system_->cards[hit_.item], time); break;
        default: describeProcessor(c, time); break;
        }
        break;
    case HitKind::None: break;
    }
    ImGui::EndTooltip();
}
}

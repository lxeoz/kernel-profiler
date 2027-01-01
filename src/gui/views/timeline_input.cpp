#include "gui/views/timeline_view.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace kprof::gui::timeline
{
namespace
{
constexpr double kWheelZoom = 1.25, kKeyPan = 0.12;
}

// Call it right after the item that covers the area.
void TimelineView::trackPointer(ViewContext& context, Place place)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemHovered())
    {
        hovered_ = place;
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    }
    // Space and Enter also activate an item, so it checks the mouse buttons.
    if (ImGui::IsItemActivated() && (io.MouseDown[0] || io.MouseDown[1]))
    {
        gesture_ = Gesture::Pressed;
        pressedAt_ = place;
        pressedRight_ = !io.MouseDown[0];
        pressedLabel_ = io.MousePos.x < layout_.left;
        anchor_ = view_.timeAt(io.MousePos.x - layout_.left);
        rangeBefore_ = context.selection().range;
    }
    if (pressedAt_ != place || gesture_ == Gesture::None) return;
    if (ImGui::IsItemActive()) drag(context);
    else
    {
        if (gesture_ == Gesture::Pressed && !pressedRight_) click(context);
        if (gesture_ == Gesture::Pressed && pressedRight_ && !pressedLabel_) openMenu(context);
        if (gesture_ == Gesture::Range)
        {
            // select() ends the changes made with preview(), and leaves a single step in the history.
            focus_ = Focus::Range;
            context.select([range = seenRange_](Selection& s) { s.range = range; });
        }
        gesture_ = Gesture::None;
    }
}

void TimelineView::drag(ViewContext& context)
{
    const ImGuiIO& io = ImGui::GetIO();
    const float x = io.MousePos.x - layout_.left;
    if (gesture_ == Gesture::Pressed && !pressedLabel_ && ImGui::IsMouseDragPastThreshold(pressedRight_ ? 1 : 0, px(4)))
    {
        gesture_ = pressedRight_ || io.KeyShift || pressedAt_ == Place::Ruler ? Gesture::Range : Gesture::Pan;
        // The point that was grabbed stays under the pointer, including the distance moved before the drag was recognized.
        if (gesture_ == Gesture::Pan) view_.pan(view_.xOf(anchor_) - x + io.MouseDelta.x);
    }
    if (gesture_ == Gesture::Pan)
    {
        view_.pan(-io.MouseDelta.x);
        if (pressedAt_ == Place::Lanes) scroll_ -= io.MouseDelta.y;
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (gesture_ != Gesture::Range) return;

    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    // Beyond the edge the view scrolls, faster the further out the pointer is.
    const float beyond = x < 0 ? x : std::max(0.0f, x - (float)view_.width());
    if (beyond != 0)
    {
        view_.pan(std::clamp(beyond * 0.25f, -60.0f, 60.0f));
        context.animate();
    }
    const TimeRange whole = view_.whole();
    const int64_t time = std::clamp(view_.timeAt(std::clamp(x, 0.0f, (float)view_.width())), whole.t0, whole.t1);
    TimeRange range{ std::min(anchor_, time), std::max(anchor_, time) };
    if (range.empty()) range.t1 = range.t0 + 1;
    seenRange_ = range;
    context.preview([range](Selection& s) { s.range = range; });
}

void TimelineView::click(ViewContext& context)
{
    const Trace& trace = context.trace();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (pressedLabel_)
    {
        if (const Row* row = pressedAt_ == Place::Lanes ? rows_.at(mouse.y - layout_.rowsTop) : nullptr) clickLabel(context, *row);
        return;
    }
    if (const Row* row = pressedAt_ == Place::Lanes ? rows_.at(mouse.y - layout_.rowsTop) : nullptr; row && (row->kind == RowKind::Header || row->kind == RowKind::More))
    {
        clickLabel(context, *row);
        return;
    }
    const Hit hit = pick(mouse);
    switch (hit.kind)
    {
    case HitKind::Frame:
        seenFrame_ = strip_->windows[hit.item].frame;
        focus_ = Focus::Frame;
        context.select([frame = *seenFrame_](Selection& s) { s.frame = frame; });
        break;
    case HitKind::Run:
    case HitKind::Gap:
    {
        const Run& run = trace.schedule.runs[hit.item];
        run_ = hit.item;
        runOnCpu_ = hit.row->kind == RowKind::Cpu;
        focus_ = Focus::Run;
        const uint32_t thread = run.thread;
        // Marked as seen, so that it does not scroll to the lane of the thread. From a CPU lane that would
        // lose the position, so it only happens when another view selects the thread.
        seenThread_ = thread;
        context.select([thread, process = trace.threads[thread].process, cpu = (uint32_t)run.cpu](Selection& s) {
            s.thread = thread;
            s.process = process;
            s.cpu = cpu;
        });
        break;
    }
    case HitKind::Burst: case HitKind::Plot: case HitKind::Limit: case HitKind::SoundCut: case HitKind::Pipeline: break;
    case HitKind::Packet:
        context.select([process = trace.graphics.packets[hit.item].process](Selection& s) {
            if (s.process != process) s.thread.reset();
            s.process = process;
        });
        break;
    case HitKind::Interrupt:
        context.select([name = context.names().name(trace.interrupts[hit.item].routine), cpu = trace.interrupts[hit.item].cpu](Selection& s) {
            s.function = name;
            s.cpu = cpu;
        });
        break;
    case HitKind::Io:
    case HitKind::Segment:
    {
        const uint32_t thread = hit.kind == HitKind::Io ? trace.schedule.io[hit.item].thread : path_.chain->segments[hit.item].thread;
        if (thread < trace.threads.size()) scrollToThread_ = thread;
        break;
    }
    case HitKind::None: run_ = kNoIndex; break;
    }
    if (ImGui::GetIO().MouseClickedLastCount[0] == 2)
    {
        if (hit.kind == HitKind::None) fitSelection(context);
        else fit(context, hit);
    }
}

void TimelineView::openMenu(ViewContext& context)
{
    const Hit hit = pick(ImGui::GetIO().MousePos);
    if (hit.kind == HitKind::Run) menu_.openForRun(context, hit.item);
    if (hit.kind == HitKind::Gap) menu_.openForGap(context, hit.item);
    if (hit.kind == HitKind::Interrupt) menu_.openForInterrupt(context, hit.item);
}

void TimelineView::clickLabel(ViewContext& context, const Row& row)
{
    const uint32_t index = row.index;
    switch (row.kind)
    {
    case RowKind::Header: options_.collapsed[(size_t)row.group] ^= true; break;
    case RowKind::More: options_.allThreads ^= true; break;
    case RowKind::Cpu: context.select([index](Selection& s) { s.cpu = s.cpu == index ? std::nullopt : std::optional(index); }); break;
    case RowKind::Thread:
        run_ = kNoIndex;
        seenThread_ = context.selection().thread == index ? std::nullopt : std::optional(index);
        context.select([thread = seenThread_, process = context.trace().threads[index].process](Selection& s) {
            s.thread = thread;
            if (thread) s.process = process;
        });
        break;
    case RowKind::Engine: case RowKind::Disk: case RowKind::Faults: case RowKind::Received: case RowKind::OthersReceived:
    case RowKind::Memory: case RowKind::ProgramMemory: case RowKind::VideoMemory: case RowKind::MovedOut: case RowKind::Speed: case RowKind::Parked: case RowKind::Limits:
    case RowKind::CardSpeed: case RowKind::CardPower: case RowKind::SoundCuts: break;
    }
}

void TimelineView::wheel()
{
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered_ == Place::None || (io.MouseWheel == 0 && io.MouseWheelH == 0)) return;
    if (io.MouseWheelH != 0) view_.pan(-io.MouseWheelH * kKeyPan * view_.width());
    if (io.MouseWheel == 0) return;
    const float x = io.MousePos.x - layout_.left;
    if (io.KeyShift) view_.pan(-io.MouseWheel * kKeyPan * view_.width());
    else if (io.KeyCtrl || x < 0) scroll_ -= io.MouseWheel * px(66);
    else view_.zoom(std::pow(kWheelZoom, -io.MouseWheel), std::min(x, (float)view_.width()));
}

void TimelineView::keyboard(ViewContext& context)
{
    // Shortcut() only works when this view has the focus, and takes the arrow keys from the navigation
    // between buttons.
    auto key = [](std::initializer_list<ImGuiKeyChord> chords) {
        bool pressed = false;
        for (ImGuiKeyChord chord : chords) pressed |= ImGui::Shortcut(chord, ImGuiInputFlags_Repeat);
        return pressed;
    };
    const float x = ImGui::GetIO().MousePos.x - layout_.left;
    const double at = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && x >= 0 && x < (float)view_.width() ? x : view_.width() / 2.0;
    if (key({ ImGuiKey_LeftArrow, ImGuiKey_A })) view_.pan(-kKeyPan * view_.width());
    if (key({ ImGuiKey_RightArrow, ImGuiKey_D })) view_.pan(kKeyPan * view_.width());
    if (key({ ImGuiKey_Equal, ImGuiMod_Shift | ImGuiKey_Equal, ImGuiKey_KeypadAdd, ImGuiKey_W })) view_.zoom(1 / kKeyZoom, at);
    if (key({ ImGuiKey_Minus, ImGuiKey_KeypadSubtract, ImGuiKey_S })) view_.zoom(kKeyZoom, at);
    if (key({ ImGuiKey_UpArrow })) scroll_ -= px(44);
    if (key({ ImGuiKey_DownArrow })) scroll_ += px(44);
    if (key({ ImGuiKey_PageUp })) scroll_ -= layout_.lanes.height * 0.9f;
    if (key({ ImGuiKey_PageDown })) scroll_ += layout_.lanes.height * 0.9f;
    if (key({ ImGuiKey_F })) fitSelection(context);
    if (key({ ImGuiKey_N })) stepSlowFrame(context, 1);
    if (key({ ImGuiKey_P })) stepSlowFrame(context, -1);
    if (key({ ImGuiKey_Home })) view_.showAll();
    if (key({ ImGuiKey_T })) options_.allThreads ^= true;
    if (key({ ImGuiKey_R }))
    {
        focus_ = Focus::Range;
        seenRange_ = view_.visible();
        context.select([range = seenRange_](Selection& s) { s.range = range; });
    }
    if (!ImGui::Shortcut(ImGuiKey_Escape)) return;
    const TimeRange whole = view_.whole();
    if (gesture_ != Gesture::None)
    {
        if (gesture_ == Gesture::Range)
        {
            seenRange_ = rangeBefore_;
            context.select([range = rangeBefore_](Selection& s) { s.range = range; });
        }
        gesture_ = Gesture::Cancelled;
    }
    else if (context.selection().range != whole)
    {
        seenRange_ = whole;
        context.select([whole](Selection& s) { s.range = whole; });
    }
    else view_.showAll();
}

void TimelineView::overviewInput()
{
    if (ImGui::IsItemHovered()) ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0) view_.zoom(std::pow(kWheelZoom, -ImGui::GetIO().MouseWheel), view_.width() / 2.0);
    if (!ImGui::IsItemActive() || !ImGui::GetIO().MouseDown[0]) return;
    const TimeRange whole = view_.whole();
    const double share = std::clamp((ImGui::GetIO().MousePos.x - layout_.left) / (layout_.right - layout_.left), 0.0f, 1.0f);
    const int64_t time = whole.t0 + (int64_t)(share * (double)whole.length());
    view_.pan(view_.xOf(time) - view_.width() / 2.0);
}

void TimelineView::fitSelection(const ViewContext& context)
{
    const Selection& selection = context.selection();
    const FrameWindow* window = selectedWindow();
    const bool run = run_ != kNoIndex, range = selection.range != view_.whole();
    auto showRun = [&] { fit(context, { .kind = HitKind::Run, .item = run_ }); };
    auto showFrame = [&] { view_.show({ window->t0, window->t1 }, kFrameShare); };
    auto showRange = [&] { view_.show(selection.range, kFitShare); };
    // Zooms to the last thing selected or, if it is gone, to whatever is still selected.
    if (focus_ == Focus::Run && run) showRun();
    else if (focus_ == Focus::Frame && window) showFrame();
    else if (range) showRange();
    else if (window) showFrame();
    else if (run) showRun();
}

std::optional<TimeRange> TimelineView::extentOf(const Trace& trace, const Hit& hit) const
{
    if (hit.span.count > 1) return TimeRange{ hit.span.t0, hit.span.t1 };
    switch (hit.kind)
    {
    case HitKind::None: case HitKind::Plot: break;
    case HitKind::Frame: return TimeRange{ strip_->windows[hit.item].t0, strip_->windows[hit.item].t1 };
    case HitKind::Segment: return TimeRange{ path_.chain->segments[hit.item].t0, path_.chain->segments[hit.item].t1 };
    case HitKind::Run: return TimeRange{ trace.schedule.runs[hit.item].t0, trace.schedule.runs[hit.item].t1 };
    case HitKind::Gap: return TimeRange{ hit.span.t0, hit.span.t1 };
    case HitKind::Interrupt: return TimeRange{ trace.interrupts[hit.item].t0, trace.interrupts[hit.item].t1 };
    case HitKind::Packet: return TimeRange{ trace.graphics.packets[hit.item].t0, trace.graphics.packets[hit.item].t1 };
    case HitKind::Burst: case HitKind::Limit: case HitKind::SoundCut: return TimeRange{ hit.span.t0, hit.span.t1 };
    case HitKind::Pipeline: return TimeRange{ trace.pipelines.builds[hit.item].t0, trace.pipelines.builds[hit.item].t1 };
    case HitKind::Io: return TimeRange{ trace.schedule.io[hit.item].t0, trace.schedule.io[hit.item].t1 };
    }
    return {};
}

void TimelineView::fit(const ViewContext& context, const Hit& hit)
{
    if (auto extent = extentOf(context.trace(), hit)) view_.show(*extent, kFrameShare);
}

void TimelineView::stepSlowFrame(const ViewContext& context, int direction)
{
    if (!strip_ || strip_->slow.empty()) return;
    const std::vector<uint32_t>& slow = strip_->slow;
    // Starts from the selected frame or, if there is none, from the middle of the view.
    const int64_t middle = view_.timeAt(view_.width() / 2.0);
    uint32_t from = 0;
    if (selectedFrame_) from = *selectedFrame_;
    else from = (uint32_t)(std::ranges::lower_bound(strip_->windows, middle, {}, &FrameWindow::t0) - strip_->windows.begin());
    auto next = direction > 0 ? std::ranges::upper_bound(slow, from) : std::ranges::lower_bound(slow, from);
    if (direction > 0 && next == slow.end()) next = slow.begin();       // wraps around, like any search
    if (direction < 0) next = next == slow.begin() ? slow.end() - 1 : next - 1;
    // Not marked as seen, so that the view scrolls to it.
    context.select([frame = strip_->windows[*next].frame](Selection& s) { s.frame = frame; });
}

const LaneSpan* TimelineView::spanUnder(const LaneIndex& lane, double x, double reach)
{
    lane.query({ view_.timeAt(x - reach - 1), view_.timeAt(x + reach + 1) }, view_.ticksPerPixel(), near_);
    return spanAt(near_, view_, x, reach);
}

TimelineView::Hit TimelineView::pick(ImVec2 mouse)
{
    Hit hit;
    const double x = mouse.x - layout_.left, reach = px(3);
    if (x < 0 || x >= view_.width()) return hit;
    auto found = [&](HitKind kind, const LaneSpan& span, uint32_t item, const Row* row, Band band) { hit = { kind, item, span, row, band }; };

    if (hovered_ == Place::Frames && strip_)
    {
        if (const LaneSpan* span = spanUnder(strip_->lane, x, 1)) found(HitKind::Frame, *span, span->item, nullptr, layout_.frames);
        return hit;
    }
    if (hovered_ == Place::Path)
    {
        if (uint32_t segment = segmentAt(view_, path_, x); segment != kNoIndex) found(HitKind::Segment, {}, segment, nullptr, layout_.path);
        return hit;
    }
    if (hovered_ != Place::Lanes) return hit;
    const Row* row = rows_.at(mouse.y - layout_.rowsTop);
    if (!row || (!row->lane && !row->plot)) return hit;
    const Band band{ layout_.rowsTop + row->y, row->height };
    if (row->plot)
    {
        if (row->plot->at(view_.timeAt(x))) found(HitKind::Plot, {}, row->index, row, band);
        return hit;
    }

    if (row->kind == RowKind::Cpu)
    {
        // Interrupts are at the top edge of a CPU lane. On an idle CPU, the whole height points at them.
        auto interrupt = [&] {
            const auto& depths = system_->interrupts[row->index];
            for (size_t i = depths.size(); i-- > 0 && hit.kind == HitKind::None;)
                if (const LaneSpan* span = spanUnder(depths[i], x, i ? 0 : reach)) found(HitKind::Interrupt, *span, span->item, row, band);
        };
        if (mouse.y < band.y + band.height * 0.4f) interrupt();
        if (hit.kind == HitKind::None)
            if (const LaneSpan* span = spanUnder(*row->lane, x, reach)) found(HitKind::Run, *span, span->item, row, band);
        if (hit.kind == HitKind::None) interrupt();
        return hit;
    }
    if (row->pipelines && mouse.y < band.y + band.height * 0.4f)
        if (const LaneSpan* span = spanUnder(*row->pipelines, x, reach))
        {
            found(HitKind::Pipeline, *span, span->item, row, band);
            return hit;
        }
    if (const LaneSpan* span = spanUnder(*row->lane, x, reach))
    {
        const HitKind kind = row->kind == RowKind::Engine ? HitKind::Packet : row->kind == RowKind::Received || row->kind == RowKind::OthersReceived ? HitKind::Burst
            : row->kind == RowKind::Limits ? HitKind::Limit : row->kind == RowKind::SoundCuts ? HitKind::SoundCut : row->kind != RowKind::Thread ? HitKind::Io : span->state == LaneState::Active ? HitKind::Run : HitKind::Gap;
        found(kind, *span, span->item, row, band);
    }
    return hit;
}
}

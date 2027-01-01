#include "gui/views/timeline_view.h"
#include "analysis/diagnosis_text.h"
#include "gui/views/functions_scope.h"
#include "gui/views/timeline_text.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui::timeline
{
namespace
{
constexpr float kLeastLabelWidth = 90;
constexpr float kOverviewHeight = 24, kRulerHeight = 24, kFramesHeight = 84, kLeastFramesHeight = 44, kPathHeight = 20;
constexpr size_t kMostInvolved = 8;
}

// ---- Data ------------------------------------------------------------------------

void TimelineView::prepare(ViewContext& context)
{
    const Trace& trace = context.trace();
    const Selection& selection = context.selection();
    if (!attached_)
    {
        attached_ = true;
        view_.attach({ trace.start, trace.end }, trace.frequency);
        seenRange_ = { trace.start, trace.end };
    }

    const std::optional<uint32_t> frame = selection.frame && *selection.frame < trace.graphics.frames.size() ? selection.frame : std::nullopt;
    uint32_t process = system_->mainProcess;
    if (selection.process) process = *selection.process;
    else if (frame) process = trace.graphics.frames[*frame].process;
    process_ = processQuery_.get(context.document(), process, UsesNames::No,
        [process](const AnalysisContext& c, std::stop_token stop) { return buildProcessLanes(c, process, stop); });
    incomplete_ = (!process_ || processQuery_.stale()) && processQuery_.error().empty();

    // The strip of the selected frame, else that of the selected process, else the main one.
    strip_ = system_->strips.empty() ? nullptr : &system_->strips[0];
    auto own = std::ranges::find(system_->strips, process, &FrameStrip::process);
    if (own != system_->strips.end()) strip_ = &*own;
    selectedFrame_.reset();
    if (frame)
        if (const FramePlace place = system_->places[*frame]; place.strip != kNoIndex)
        {
            strip_ = &system_->strips[place.strip];
            selectedFrame_ = place.position;
        }
    prepareFrame(context);

    // The path of a frame often goes through other processes.
    std::vector<uint32_t> involved;
    auto add = [&](uint32_t thread) {
        if (thread >= trace.threads.size() || trace.threads[thread].process == process || involved.size() >= kMostInvolved) return;
        const uint32_t owner = trace.threads[thread].process;
        if (owner < trace.processes.size() && trace.processes[owner].pid && !std::ranges::contains(involved, thread)) involved.push_back(thread);
    };
    std::vector<uint32_t> keep;
    if (path_.chain)
    {
        for (size_t i = 0; i < path_.culprits.size(); ++i)
            if (path_.culprits[i]) { add(path_.chain->segments[i].thread); add(path_.chain->segments[i].occupant); }
        for (const ChainHop& hop : path_.chain->hops) { add(hop.thread); keep.push_back(hop.thread); }
    }
    if (selection.thread) keep.push_back(*selection.thread);
    const std::vector<ThreadLane>* involvedLanes = nullptr;
    if (!involved.empty())
        involvedLanes = involvedQuery_.get(context.document(), involved, UsesNames::No,
            [involved](const AnalysisContext& c, std::stop_token stop) { return buildThreadLanes(c, involved, stop); });
    if (!involved.empty() && (!involvedLanes || involvedQuery_.stale()) && involvedQuery_.error().empty()) incomplete_ = true;

    // The cache is keyed by the address of the lane, and new lanes may reuse the addresses of old ones.
    const std::array<uint64_t, 3> generations{ systemQuery_.generation(), processQuery_.generation(), involvedQuery_.generation() };
    if (std::exchange(generations_, generations) != generations) lanes_.clear();

    rows_.build(*system_, process_, involvedLanes, keep, options_);

    // When something is selected the rest is dimmed, but keeps its hue.
    brightThread_ = selection.thread;
    const Palette& p = palette();
    if (std::pair now(selection.process, selection.thread); colorsFor_ != now || !look_)
    {
        colorsFor_ = now;
        ++look_;
    }
    processColors_.resize(trace.processes.size());
    for (uint32_t i = 0; i < processColors_.size(); ++i)
    {
        const uint8_t slot = system_->slots[i];
        const ImU32 color = slot == kNoSlot ? p.otherProcess : p.process[slot];
        const bool dim = selection.process && *selection.process != i;
        processColors_[i] = mix(color, p.surface, dim ? 0.62f : slot == kNoSlot ? 0.25f : 0.0f);
    }
}

TimelineView::Explained TimelineView::explain(const AnalysisContext& context, uint32_t process)
{
    Explained explained{ .process = process, .blame = blameFrames(context.trace(), &context.names(), { .process = process }) };
    explained.causes = slowCauses(explained.blame);
    return explained;
}

void TimelineView::prepareFrame(ViewContext& context)
{
    path_ = {};
    causes_ = nullptr;
    Document& document = context.document();
    const bool busy = document.symbols().busy;

    // Explaining a frame needs the ones around it, so all of them are explained at once.
    const Explained* explained = nullptr;
    if (strip_ && !strip_->slow.empty())
    {
        const uint32_t process = strip_->process;
        explained = explainQuery_.get(document, { process, busy }, UsesNames::No, [process](const AnalysisContext& c, std::stop_token) { return explain(c, process); });
        // While the new result arrives, the old one may be about another program.
        if (explained && explained->process == process) causes_ = &explained->causes;
    }
    const FrameWindow* window = selectedWindow();
    if (!window) return;
    const SlowFrame* slow = nullptr;
    if (window->verdict == FrameVerdict::Slow)
    {
        if (explained)
            for (const SequenceBlame& sequence : explained->blame.sequences)
            {
                auto found = std::ranges::find(sequence.slow, window->frame, [](const SlowFrame& s) { return s.window.frame; });
                if (found != sequence.slow.end()) slow = &*found;
            }
        if ((!explained || explainQuery_.stale()) && explainQuery_.error().empty()) incomplete_ = true;
    }
    if (slow)
    {
        path_ = makePath(&slow->chain, slow);
        return;
    }
    // Until the explanation is ready, or if the frame was not slow, at least shows where its time went.
    const uint32_t frame = window->frame;
    const WakeChain* chain = chainQuery_.get(document, { frame, busy }, UsesNames::No,
        [frame, t0 = window->t0, t1 = window->t1](const AnalysisContext& c, std::stop_token) {
            return WakeChainWalker(c.trace(), &c.names()).walk(c.trace().graphics.frames[frame].thread, t0, t1);
        });
    if (chain && !chainQuery_.stale()) path_ = makePath(chain, nullptr);
    else if (chainQuery_.error().empty()) incomplete_ = true;
}

// Scrolls to what another view selected. What was selected here is already visible.
void TimelineView::followSelection(ViewContext& context)
{
    const Selection& selection = context.selection();
    if (gesture_ == Gesture::Range) return;
    if (selection.range != seenRange_)
    {
        seenRange_ = selection.range;
        focus_ = Focus::Range;
        const TimeRange visible = view_.visible();
        const bool inSight = selection.range.t0 >= visible.t0 && selection.range.t1 <= visible.t1 && selection.range.length() > visible.length() / 20;
        if (selection.range != view_.whole() && !selection.range.empty() && !inSight) view_.show(selection.range, kFitShare);
    }
    if (selection.frame != seenFrame_)
    {
        seenFrame_ = selection.frame;
        if (const FrameWindow* window = selectedWindow())
        {
            focus_ = Focus::Frame;
            const TimeRange visible = view_.visible(), extent{ window->t0, window->t1 };
            const bool inSight = extent.t0 >= visible.t0 && extent.t1 <= visible.t1 && extent.length() > visible.length() / 8;
            if (!inSight) view_.show(extent, kFrameShare);
            // Scrolls to the presenting thread, because the path of the frame is drawn around it.
            scrollToThread_ = context.trace().graphics.frames[window->frame].thread;
        }
    }
    if (selection.thread != seenThread_)
    {
        seenThread_ = scrollToThread_ = selection.thread;
        if (run_ != kNoIndex && (!selection.thread || context.trace().schedule.runs[run_].thread != *selection.thread)) run_ = kNoIndex;
    }
    // The lanes of the path arrive later and push the others down, so it keeps following the thread until then.
    if (scrollToThread_)
        if (const Row* row = rows_.thread(*scrollToThread_))
        {
            const float top = layout_.lanes.y - layout_.rowsTop, bottom = top + layout_.lanes.height;
            if (row->y < top || row->y + row->height > bottom) scroll_ = row->y + row->height / 2 - (top + bottom) / 2;
            if (!incomplete_) scrollToThread_.reset();
        }
}

// ---- Layout ----------------------------------------------------------------------

void TimelineView::place(ImVec2 space)
{
    Layout& l = layout_;
    l.origin = ImGui::GetCursorScreenPos();
    l.labelWidth = std::round(std::clamp(px(labelWidth_), px(kLeastLabelWidth), std::max(px(kLeastLabelWidth), space.x * 0.4f)));
    l.left = l.origin.x + l.labelWidth;
    l.right = std::max(l.left + 1, std::floor(l.origin.x + space.x - ImGui::GetStyle().ScrollbarSize));
    float y = l.origin.y;
    auto take = [&](float height) {
        const Band band{ y, std::round(height) };
        y += band.height;
        return band;
    };
    l.overview = take(px(kOverviewHeight));
    take(px(4));
    l.ruler = take(px(kRulerHeight));
    l.frames = l.path = { y, 0 };
    if (strip_)
    {
        l.frames = take(std::clamp(space.y * 0.16f, px(kLeastFramesHeight), px(kFramesHeight)));
        take(px(4));
        l.path = take(px(kPathHeight));
        take(px(4));
    }
    l.lanes = { y, std::max(px(40), l.origin.y + space.y - y) };
}

void TimelineView::drawToolbar(ViewContext& context)
{
    const Trace& trace = context.trace();
    const float available = ImGui::GetContentRegionAvail().x, start = ImGui::GetCursorPosX(), side = ImGui::GetFrameHeight(), padding = ImGui::GetStyle().FramePadding.x;
    auto widthOf = [](const std::string& value) { return ImGui::CalcTextSize(value.c_str()).x; };

    // The length of the selected range and the number of frames in it.
    const TimeRange range = context.selection().range;
    std::string length, frames;
    if (range != view_.whole())
    {
        length = formatDuration(trace, range.length()) + " selected";
        if (strip_)
        {
            const size_t count = framesIn(*strip_, range);
            frames = " · " + formatCount(count) + (count == 1 ? " frame" : " frames");
        }
    }
    const char* copy = "Copy range";
    const float rangeWidth = widthOf(length + frames) + px(8) + CopyButton::widthOf(copy);

    std::string slow;
    float slowWidth = 0;
    if (strip_ && !strip_->slow.empty())
    {
        const std::string all = formatCount(strip_->slow.size());
        slow = all + (strip_->slow.size() == 1 ? " slow frame" : " slow frames");
        // Reserves the largest width it can have, so that the button after it does not move while it is being clicked.
        slowWidth = std::max(widthOf(slow), widthOf(std::format("Slow frame {} of {}", all, all)));
        if (selectedFrame_)
            if (auto at = std::ranges::lower_bound(strip_->slow, *selectedFrame_); at != strip_->slow.end() && *at == *selectedFrame_)
                slow = std::format("Slow frame {} of {}", formatCount((uint64_t)(at - strip_->slow.begin()) + 1), all);
    }
    const std::string visible = formatDuration(trace, view_.visible().length()) + " in view";

    // A text that does not fit is left out completely: first the visible duration, and last the selection.
    const float gap = px(kToolbarGap);
    float room = available + padding - (side * 3 + gap * 2 + widthOf("Fit selection") + widthOf("Whole capture") + padding * 4);
    auto fits = [&](bool wanted, float width) {
        if (!wanted || width > room) return false;
        room -= width;
        return true;
    };
    const bool withRange = fits(!length.empty(), rangeWidth + gap), withSlow = fits(!slow.empty(), side * 2 + slowWidth + gap), withVisible = fits(true, widthOf(visible));

    beginFlatButtons();
    if (iconButton("##out", Icon::Minus, "Zoom out (−, or the mouse wheel)")) view_.zoom(kKeyZoom, view_.width() / 2.0);
    ImGui::SameLine(0, 0);
    if (iconButton("##in", Icon::Plus, "Zoom in (+, or the mouse wheel)")) view_.zoom(1 / kKeyZoom, view_.width() / 2.0);
    toolbarGap();
    if (flatButton("Fit selection", focus_ != Focus::None)) fitSelection(context);
    tooltip("Fill the width with what is selected (F, or double-click)");
    ImGui::SameLine(0, 0);
    if (flatButton("Whole capture", !view_.showsAll())) view_.showAll();
    tooltip("Show everything (Home, or Esc)");
    if (withSlow)
    {
        toolbarGap();
        if (iconButton("##previous", Icon::Previous, "Previous slow frame (P)")) stepSlowFrame(context, -1);
        ImGui::SameLine(0, std::floor((slowWidth - widthOf(slow)) / 2));
        const float from = ImGui::GetItemRectMax().x;
        ImGui::AlignTextToFramePadding();
        mutedText(slow);
        tooltip("A slow frame takes " + slowRuleText() + ".");
        ImGui::SameLine(0, 0);
        ImGui::SetCursorScreenPos({ from + slowWidth, ImGui::GetCursorScreenPos().y });
        if (iconButton("##next", Icon::Next, "Next slow frame (N)")) stepSlowFrame(context, 1);
    }
    if (withRange)
    {
        toolbarGap();
        ImGui::AlignTextToFramePadding();
        text(length);
        if (!frames.empty())
        {
            ImGui::SameLine(0, 0);
            mutedText(frames);
            tooltip("Frames of " + processName(trace, strip_->process) + " that ended in the selected range.");
        }
        ImGui::SameLine(0, px(8));
        if (copyRange_.draw(context, copy, "Copy when the range starts and ends, in seconds from the start of the capture.", true)) copyRange_.copy(context, rangeText(trace, range));
    }
    if (withVisible)
    {
        ImGui::SameLine(start + available - side - px(4) - widthOf(visible));
        ImGui::AlignTextToFramePadding();
        mutedText(visible);
    }
    ImGui::SameLine(start + available - side);
    iconButton("##help", Icon::Help,
        "Wheel: zoom at the pointer\n"
        "Drag: move · Shift+wheel: move sideways · Ctrl+wheel: scroll the lanes\n"
        "Shift+drag, right-drag or drag on the time scale: select a range\n"
        "Click: select · Double-click: select and fit\n"
        "Arrow keys or A, D: move · + and −, or W, S: zoom · Up, Down: scroll\n"
        "F: fit the selection · R: select what is in view · N, P: next and previous slow frame\n"
        "T: quiet threads too, or not\n"
        "Home: whole capture · Esc: remove the range, then whole capture");
}

void TimelineView::draw(ViewContext& context)
{
    system_ = systemQuery_.get(context.document(), 0, UsesNames::No, [](const AnalysisContext& c, std::stop_token stop) { return buildSystemLanes(c, stop); });
    if (!system_)
    {
        if (systemQuery_.error().empty()) emptyState("Preparing the timeline…", "Arranging every context switch, frame and interrupt by time.");
        else emptyState("The timeline could not be prepared", systemQuery_.error());
        return;
    }
    if (context.trace().schedule.runs.empty())
    {
        emptyState("Nothing to show over time", "This capture has no context switches.");
        return;
    }
    prepare(context);
    drawToolbar(context);

    const ImVec2 space = ImGui::GetContentRegionAvail();
    place(space);
    view_.resize((int)(layout_.right - layout_.left));
    hovered_ = Place::None;
    lanes_.beginFrame();

    // All the input is handled before painting anything, so that every part shows the same range.
    constexpr ImGuiButtonFlags kButtons = ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight;
    auto area = [&](const char* id, Band band) {
        ImGui::SetCursorScreenPos({ layout_.origin.x, band.y });
        ImGui::InvisibleButton(id, { layout_.right - layout_.origin.x, std::max(band.height, 1.0f) }, kButtons);
    };
    area("overview", layout_.overview);
    overviewInput();
    // The splitter goes on top of the areas that it separates.
    ImGui::SetCursorScreenPos({ layout_.left - px(4), layout_.ruler.y });
    ImGui::InvisibleButton("divider", { px(8), std::max(1.0f, layout_.lanes.y - layout_.ruler.y) });
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive()) labelWidth_ = std::max(kLeastLabelWidth, (ImGui::GetIO().MousePos.x - layout_.origin.x) / px(1));
    area("ruler", layout_.ruler);
    trackPointer(context, Place::Ruler);
    if (strip_)
    {
        area("frames", layout_.frames);
        trackPointer(context, Place::Frames);
        area("path", layout_.path);
        trackPointer(context, Place::Path);
    }

    keyboard(context);          // outside the child window, so that it works with the focus anywhere in the view

    ImGui::SetCursorScreenPos({ layout_.origin.x, layout_.lanes.y });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_NoMove;
    if (ImGui::BeginChild("lanes", { space.x, layout_.lanes.height }, ImGuiChildFlags_NavFlattened, kFlags))
    {
        layout_.rowsTop = std::round(ImGui::GetCursorScreenPos().y);
        // If there are few lanes it is taller than them, so that dragging also works on the empty part.
        ImGui::InvisibleButton("surface", { layout_.right - layout_.origin.x, std::max(rows_.height() + px(12), layout_.lanes.height) }, kButtons);
        trackPointer(context, Place::Lanes);
        wheel();
        followSelection(context);
        if (scroll_ != 0) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + std::exchange(scroll_, 0.0f), 0.0f, ImGui::GetScrollMaxY()));

        hit_ = gesture_ == Gesture::Pan || gesture_ == Gesture::Range ? Hit{} : pick(ImGui::GetIO().MousePos);
        paintLanes(context);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    paintPinned(context);
    paintCursor(context.trace());
    drawTooltip(context);
    menu_.draw(context);
    if (lanes_.catchingUp()) context.animate();
}

const RegisterView registration{ { "timeline", "Timeline", DockArea::Main, 20 }, makeView<TimelineView> };
}

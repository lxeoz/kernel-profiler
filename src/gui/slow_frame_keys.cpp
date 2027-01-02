#include "gui/slow_frame_keys.h"
#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr std::chrono::seconds kNoteFor{ 4 };
}

void SlowFrameKeys::update(ViewContext& context)
{
    picker_.attach(context.document());
    if (!picker_.empty()) picker_.follow(context);

    // With a dialog open they would change the views behind it.
    if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
    {
        constexpr ImGuiInputFlags kFlags = ImGuiInputFlags_Repeat | ImGuiInputFlags_RouteGlobal;
        const bool next = ImGui::Shortcut(ImGuiKey_F8, kFlags), previous = ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_F8, kFlags);
        steps_ += (int)next - (int)previous;
    }
    if (!steps_) return;

    if (picker_.empty() || picker_.undecided(context))
    {
        steps_ = 0;
        return say(context, picker_.empty() ? "No frames in this capture" : "No game in this capture: choose a program in Stutters first", context.selection().frame);
    }
    const std::vector<Strip>* strips = strips_.get(context.document(), 0, UsesNames::No, [](const AnalysisContext& c, std::stop_token) {
        std::vector<Strip> all;
        for (const FrameSequence& sequence : judgeFrames(c.trace(), { .programs = &c.programs() }))
        {
            Strip& strip = all.emplace_back(Strip{ sequence.process, sequence.swapChain, {} });
            std::ranges::copy_if(sequence.frames, std::back_inserter(strip.slow), [](const FrameWindow& w) { return w.verdict == FrameVerdict::Slow; });
        }
        return all;
    });
    if (!strips && strips_.error().empty()) return;         // the keys wait for them
    const int steps = std::exchange(steps_, 0);
    if (!strips) return say(context, "The slow frames could not be found: " + strips_.error(), context.selection().frame);

    const PickedProgram& chosen = picker_.chosen();
    const auto strip = std::ranges::find_if(*strips, [&](const Strip& s) { return s.process == chosen.process && s.swapChain == chosen.swapChain; });
    if (strip == strips->end() || strip->slow.empty()) return say(context, "No slow frames in " + context.trace().processes[chosen.process].name, context.selection().frame);
    step(context, strip->slow, steps);
}

void SlowFrameKeys::step(ViewContext& context, const std::vector<FrameWindow>& slow, int steps)
{
    // From the selected frame or, without one, from the start of the selected time. With nothing selected that is the start of
    // the capture.
    const Selection& selection = context.selection();
    const auto from = selection.frame ? std::ranges::lower_bound(slow, *selection.frame, {}, &FrameWindow::frame) : std::ranges::upper_bound(slow, selection.range.t0, {}, &FrameWindow::t1);
    const bool there = selection.frame && from != slow.end() && from->frame == *selection.frame;
    // Past the last one it goes on from the first, like the keys of the Timeline.
    const ptrdiff_t count = (ptrdiff_t)slow.size(), target = from - slow.begin() + steps - (steps > 0 && !there);
    const size_t index = (size_t)((target % count + count) % count);
    const FrameWindow& next = slow[index];
    selectWholeFrame(context, next);
    say(context, slow.size() == 1 ? "The only slow frame" : std::format("Slow frame {} of {}", formatCount(index + 1), formatCount(slow.size())), next.frame);
}

void SlowFrameKeys::say(ViewContext& context, std::string text, std::optional<uint32_t> frame)
{
    note_ = std::move(text);
    noteFrame_ = frame;
    noteUntil_ = std::chrono::steady_clock::now() + kNoteFor;
    context.animate();                                      // the status bar was already drawn
    context.drawAgainIn(std::chrono::duration_cast<std::chrono::milliseconds>(kNoteFor) + std::chrono::milliseconds(1));
}

std::string SlowFrameKeys::note(const Selection& selection) const
{
    return selection.frame == noteFrame_ && std::chrono::steady_clock::now() < noteUntil_ ? note_ : std::string();
}
}

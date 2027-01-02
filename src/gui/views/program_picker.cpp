#include "gui/views/program_picker.h"
#include "analysis/program_choice.h"
#include "gui/widgets.h"

#include <algorithm>
#include <format>
#include <map>

namespace kprof::gui
{
void ProgramPicker::attach(const Document& document)
{
    if (std::exchange(known_, true)) return;
    const Trace& trace = document.trace();
    std::map<std::pair<uint32_t, uint64_t>, uint32_t> counts;
    // The first Present of each window only marks where the first frame begins, and the figures do not count it either.
    // The desktop does not call Present, so its frames do not say when they began.
    for (const GameFrame& f : trace.graphics.frames)
    {
        if (f.process >= trace.processes.size()) continue;
        const auto [count, first] = counts.try_emplace({ f.process, f.swapChain }, 0);
        count->second += !first || f.cpuStart > 0;
    }
    for (const auto& [key, frames] : counts) programs_.push_back({ key.first, key.second, frames });

    const ProgramChoice& choice = document.programs();
    noGame_ = noGameText(trace, choice);
    if (programs_.empty()) return;
    auto place = [&](const PickedProgram& p) { return std::ranges::find(choice.programs, p.process, &ProgramFrames::process) - choice.programs.begin(); };
    std::map<uint32_t, uint64_t> main;
    for (const PickedProgram& p : programs_) if (!main.contains(p.process)) main[p.process] = mainSwapChain(trace, p.process);
    auto order = [&](const PickedProgram& p) { return std::tuple(place(p), p.swapChain != main[p.process], UINT32_MAX - p.frames); };
    std::ranges::stable_sort(programs_, {}, order);
    std::map<uint32_t, int> perProcess;
    for (PickedProgram& program : programs_)
    {
        const Process& process = trace.processes[program.process];
        const int number = ++perProcess[program.process];
        program.label = std::format("{} ({}){} · {} {}", process.name, process.pid, number > 1 ? std::format(", window {}", number) : "",
            formatCount(program.frames), program.frames == 1 ? "frame" : "frames");
    }
}

void ProgramPicker::adopt(const ViewContext& context)
{
    const auto& pick = context.document().pickedProgram();
    if (pick == lastPick_) return;
    lastPick_ = pick;
    if (!pick) chosen_ = 0;
    else if (const size_t index = indexOf(*pick); index < programs_.size()) chosen_ = index;
}

size_t ProgramPicker::indexOf(const Document::ProgramPick& program) const
{
    const auto found = std::ranges::find_if(programs_, [&](const PickedProgram& p) { return p.process == program.process && p.swapChain == program.swapChain; });
    return (size_t)(found - programs_.begin());
}

bool ProgramPicker::follow(const ViewContext& context)
{
    adopt(context);
    const Selection& s = context.selection();
    const Trace& trace = context.trace();
    bool frameChanged = false;
    if (s.frame != lastFrame_)
    {
        lastFrame_ = s.frame;
        frameChanged = true;
        if (s.frame && *s.frame < trace.graphics.frames.size())
        {
            const GameFrame& frame = trace.graphics.frames[*s.frame];
            if (const size_t index = indexOf({ frame.process, frame.swapChain }); index < programs_.size()) chosen_ = index;
            lastProcess_ = s.process;
            return true;
        }
    }
    if (s.process == lastProcess_) return frameChanged;
    lastProcess_ = s.process;
    // A step of an explanation selects the program that caused it. That program may also present frames,
    // but the user did not ask to see them.
    const bool evidence = s.frame && s.thread;
    if (s.process && !evidence && programs_[chosen_].process != *s.process)
    {
        if (lastPick_ && lastPick_->process == *s.process && indexOf(*lastPick_) < programs_.size()) chosen_ = indexOf(*lastPick_);
        else if (auto other = std::ranges::find(programs_, *s.process, &PickedProgram::process); other != programs_.end()) chosen_ = (size_t)(other - programs_.begin());
    }
    return frameChanged;
}

bool ProgramPicker::draw(ViewContext& context)
{
    if (programs_.size() == 1)
    {
        mutedText(programs_[0].label);
        return false;
    }
    return drawChoice(context, programs_[chosen_].label, false);
}

void ProgramPicker::drawPicked(ViewContext& context)
{
    adopt(context);
    const bool none = !lastPick_ && !noGame_.empty();
    drawChoice(context, none ? "Choose the program to look at" : programs_[chosen_].label, none);
}

bool ProgramPicker::drawNoGame(ViewContext& context)
{
    adopt(context);
    if (!undecided(context)) return false;
    drawPicked(context);
    emptyState("No game in this capture", noGame_ + " To look at the frames of one of them, choose it above.");
    return true;
}

bool ProgramPicker::undecided(const ViewContext& context) const
{
    return !noGame_.empty() && !lastPick_ && !context.selection().process && !context.selection().frame;
}

bool ProgramPicker::drawChoice(ViewContext& context, const std::string& shown, bool none)
{
    // The text has a name from the trace, so it is only the preview and not the ImGui identifier.
    if (!beginChoice("##program", shown)) return false;
    bool changed = false;
    for (size_t i = 0; i < programs_.size(); ++i)
    {
        ImGui::PushID((int)i);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool current = i == chosen_ && !none;
        if (ImGui::Selectable("##item", current, 0, { ImGui::CalcTextSize(programs_[i].label.c_str()).x, 0 }) && !current)
        {
            chosen_ = i;
            changed = true;
            // Choosing the game that was found is the same as choosing nothing, which keeps the notes about the capture.
            lastPick_.reset();
            if (i || !noGame_.empty()) lastPick_ = { programs_[i].process, programs_[i].swapChain };
            context.document().pickProgram(lastPick_);
            lastProcess_ = programs_[i].process;
            lastFrame_.reset();
            context.select([process = programs_[i].process, all = TimeRange{ context.trace().start, context.trace().end }](Selection& s) {
                if (s.frame) s.range = all;     // the range was that of a frame of the other program
                s.process = process;
                s.thread.reset();
                s.frame.reset();
                s.slow.reset();
            });
        }
        ImGui::GetWindowDrawList()->AddText(at, palette().text, programs_[i].label.c_str());
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}
}

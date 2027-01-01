#include "gui/views/timeline_menu.h"
#include "gui/views/code_link.h"
#include "gui/views/functions_scope.h"
#include "gui/views/timeline_text.h"

#include <algorithm>
#include <map>
#include <ranges>

namespace kprof::gui::timeline
{
namespace
{
constexpr size_t kMaxFunctions = 8;
constexpr size_t kMaxSamples = 20'000;      // of one run; enough to find its functions

SelectionChange threadOf(const Trace& trace, uint32_t run)
{
    const uint32_t thread = trace.schedule.runs[run].thread;
    return [thread, process = trace.threads[thread].process](Selection& s) { s.thread = thread; s.process = process; s.cpu.reset(); };
}
}

void CodeMenu::openForRun(ViewContext& context, uint32_t index)
{
    const Trace& trace = context.trace();
    const Run& run = trace.schedule.runs[index];
    std::map<std::string_view, size_t> counts;
    size_t seen = 0;
    for (auto sample = std::ranges::lower_bound(trace.samples, run.t0, {}, &Sample::time); sample != trace.samples.end() && sample->time < run.t1 && seen < kMaxSamples; ++sample)
    {
        if (sample->thread != run.thread) continue;
        ++counts[context.names().name(sample->ip)];
        ++seen;
    }
    std::vector<std::pair<std::string_view, size_t>> sorted(counts.begin(), counts.end());
    std::ranges::stable_sort(sorted, std::ranges::greater{}, [](const auto& c) { return c.second; });
    functions_.clear();
    for (const auto& [name, count] : sorted | std::views::take(kMaxFunctions)) functions_.push_back({ std::string(name), formatCount(count) + (count == 1 ? " sample" : " samples") });
    title_ = "Running here · " + formatDuration(trace, run.t1 - run.t0);
    nothing_ = "Too short: no sample was taken";
    also_ = threadOf(trace, index);
    open_ = true;
}

void CodeMenu::openForGap(ViewContext& context, uint32_t next)
{
    const Trace& trace = context.trace();
    const int32_t stack = trace.schedule.runs[next].stack;
    functions_.clear();
    if (stack >= 0 && (size_t)stack < trace.stacks.size())
    {
        // Every wait ends in the same kernel functions, so it starts from the code that called into the kernel.
        const CodeKinds kinds(trace);
        for (Frame frame : trace.stacks[(size_t)stack])
        {
            const std::string& name = context.names().name(frame);
            if (functions_.size() < kMaxFunctions && kinds.of(name) != CodeKind::Kernel && std::ranges::find(functions_, name, &MenuFunction::name) == functions_.end())
                functions_.push_back({ name, {} });
        }
    }
    title_ = "It was waiting in";
    nothing_ = "The capture does not say where";
    also_ = threadOf(trace, next);
    open_ = true;
}

void CodeMenu::openForInterrupt(ViewContext& context, uint32_t interrupt)
{
    functions_ = { { context.names().name(context.trace().interrupts[interrupt].routine), {} } };
    title_ = "Interrupt routine";
    also_ = &anyProcess;
    open_ = true;
}

void CodeMenu::draw(ViewContext& context)
{
    if (std::exchange(open_, false)) ImGui::OpenPopup("code");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
    if (ImGui::BeginPopup("code"))
    {
        heading(title_);
        if (functions_.empty()) mutedText(nothing_);
        for (size_t i = 0; i < functions_.size(); ++i)
        {
            // The label has a name from the trace, so it cannot be the ImGui identifier.
            const std::string label = "Show code of " + shortName(functions_[i].name);
            ImGui::PushID((int)i);
            const bool chosen = ImGui::Selectable("##function", false, ImGuiSelectableFlags_AllowOverlap);
            ImGui::PopID();
            ImGui::SameLine(0, 0);
            text(label);
            ImGui::SameLine(0, px(10));
            mutedText(std::string(splitName(functions_[i].name).module) + (functions_[i].detail.empty() ? "" : " · " + functions_[i].detail));
            if (!chosen) continue;
            context.select(also_);
            showCode(context, functions_[i].name);
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
}

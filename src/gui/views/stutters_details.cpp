#include "gui/views/stutters_details.h"
#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <ranges>

namespace kprof::gui
{
namespace
{
constexpr ptrdiff_t kStackRows = 8;         // the others are summed up

// The same unit and number of decimals in the whole table, so that the figures can be compared.
std::string tableMs(const Trace& trace, int64_t ticks, bool sign = false)
{
    const double ms = trace.ms(ticks);
    if (std::abs(ms) < 0.05) return "0";
    return sign ? std::format("{:+.1f} ms", ms) : std::format("{:.1f} ms", ms);
}

struct Part
{
    CauseGroup group = CauseGroup::Unknown;
    std::string label, help;
    int64_t total = 0, typical = 0;
};

// Every tick of the frame belongs to one row. What is too small for its own row is summed up in the last
// one, so the columns always add up.
std::vector<Part> partsOf(const Trace& trace, const SlowFrame& slow, FrameNamer& namer)
{
    const int64_t window = slow.window.t1 - slow.window.t0;
    const Presenter presenter = presenterOf(trace, slow);
    std::vector<Part> parts;
    Part rest{ .label = "Everything else", .total = window, .typical = slow.typical };
    auto add = [&](const FrameCause& cause) {
        if (std::max(cause.total, cause.typical) * 50 < window && !parts.empty()) return;
        Part part{ causeGroup(cause.category, cause.what), std::string(causeShortTitle(cause.category, cause.what)), std::string(causeTitle(cause, presenter)), cause.total, cause.typical };
        part.label = causeLabel(cause.category, part.label, culpritShortText(trace, presenter, cause, namer));
        const std::string culprit = culpritText(trace, cause.process, cause.thread, cause.routine, cause.category, namer), split = threadSplitText(trace, cause);
        if (!culprit.empty()) part.help += "\n" + culprit;
        if (!split.empty()) part.help += "\nBy thread: " + split;
        rest.total -= part.total;
        rest.typical -= part.typical;
        parts.push_back(std::move(part));
    };
    for (const FrameCause& cause : slow.causes) add(cause);
    if (slow.unexplained.total > 0 || slow.unexplained.typical > 0) add(slow.unexplained);
    std::ranges::stable_sort(parts, std::greater{}, [](const Part& p) { return p.total - p.typical; });
    if (rest.total > 0 || rest.typical > 0)
    {
        rest.help = "Small parts, and those that took no longer than usual.";
        parts.push_back(std::move(rest));
    }
    return parts;
}

ImU32 partColor(const Part& part)
{
    // This row has no category, so it must not look like any of them.
    if (part.label == "Everything else") return palette().grid;
    // At full opacity, the unknown part would be the brightest one of the bar.
    return part.group == CauseGroup::Unknown ? withAlpha(causeColor(part.group), 0.5f) : causeColor(part.group);
}

// One bar with all the parts. The bar of this frame and that of a normal one have the same scale.
void drawBar(const Trace& trace, const char* label, float labelWidth, float valueWidth, std::span<const Part> parts, int64_t Part::*length, int64_t scale)
{
    int64_t sum = 0;
    for (const Part& part : parts) sum += part.*length;
    const float height = px(24), gap = px(2);
    const float y = ImGui::GetCursorScreenPos().y, x = ImGui::GetCursorScreenPos().x;
    const float width = std::max(px(20), ImGui::GetContentRegionAvail().x - labelWidth - valueWidth);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float textY = y + (height - ImGui::GetTextLineHeight()) / 2;
    list->AddText({ x, textY }, palette().muted, label);

    float at = x + labelWidth;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const float full = (float)((double)(parts[i].*length) / (double)scale) * width;
        if (full <= 0) continue;
        const ImVec2 from{ at, y }, to{ at + std::max(1.0f, full - gap), y + height };
        list->AddRectFilled(from, to, partColor(parts[i]), px(2));
        if (ImGui::IsMouseHoveringRect(from, { at + full, to.y }) && ImGui::IsWindowHovered())
            ImGui::SetTooltip("%.*s\n%s", (int)parts[i].label.size(), parts[i].label.data(), formatDuration(trace, parts[i].*length).c_str());
        at += full;
    }
    const std::string value = timeText(trace, sum);
    list->AddText(fonts().strong, ImGui::GetFontSize(), { at + px(8), textY }, palette().text, value.c_str());
    ImGui::Dummy({ labelWidth + width + valueWidth, height });
}

void drawBreakdown(const Trace& trace, const std::vector<Part>& parts)
{
    heading("Where the time went");
    int64_t total = 0, typical = 0;
    for (const Part& part : parts) { total += part.total; typical += part.typical; }
    const float labelWidth = ImGui::CalcTextSize("This frame").x + px(12), valueWidth = ImGui::CalcTextSize("0000.0 ms").x + px(8);
    ImGui::Dummy({ 0, 0 });
    drawBar(trace, "Normal", labelWidth, valueWidth, parts, &Part::typical, std::max(total, typical));
    drawBar(trace, "This frame", labelWidth, valueWidth, parts, &Part::total, std::max(total, typical));

    ImGui::Dummy({ 0, px(2) });
    if (!ImGui::BeginTable("parts", 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_SizingFixedFit)) return;
    const float figure = 70;
    // In a narrow view the usual time is left out to make space for the names, because it is the total minus the extra.
    const bool tight = ImGui::GetContentRegionAvail().x < px(400);
    setupColumn("Part", 0);
    setupColumn("Normal", figure, kNumeric | (tight ? ImGuiTableColumnFlags_Disabled : 0));
    setupColumn("This frame", figure + 8, kNumeric);
    setupColumn("Extra", figure, kNumeric);
    tableHeaders({ { 1, "On average, in the normal frames around this one." } });
    for (const Part& part : parts)
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        colorSwatch(partColor(part));
        ImGui::BeginGroup();
        cellText(part.label);
        ImGui::EndGroup();
        if (!part.help.empty()) tooltip(part.label + "\n" + part.help);
        // The extra time explains the delay, and the other two figures give its context.
        const int64_t extra = part.total - part.typical;
        ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
        ImGui::TableNextColumn();
        cellNumber(tableMs(trace, part.typical));
        ImGui::TableNextColumn();
        cellNumber(tableMs(trace, part.total));
        ImGui::PopStyleColor();
        ImGui::TableNextColumn();
        const bool most = extra * 4 >= total - typical && extra > 0;
        if (most) ImGui::PushFont(fonts().strong, 0);
        cellNumber(tableMs(trace, extra, true));
        if (most) ImGui::PopFont();
    }
    ImGui::EndTable();
}
}

void paragraph(std::string_view value, ImU32 color)
{
    ImGui::PushTextWrapPos(0);
    coloredText(color, value);
    ImGui::PopTextWrapPos();
}

void StutterDetails::draw(ViewContext& context, const SharedReport& report, size_t sequence, size_t index)
{
    const Trace& trace = context.trace();
    const SlowFrame& slow = report->blame.sequences[sequence].slow[index];
    const uint32_t frame = slow.window.frame;
    const Told* told = story_.get(context.document(), { frame, report }, UsesNames::Yes, [report, sequence, index, frame](const AnalysisContext& c, std::stop_token) {
        return Told{ frame, frameStory(c.trace(), report->blame.sequences[sequence].slow[index], c.names()) };
    });
    const FrameStory* story = told && told->frame == frame ? &told->story : nullptr;

    ImGui::PushFont(fonts().strong, kSubtitleSize);
    paragraph(timeText(trace, slow.window.t1 - slow.window.t0) + " instead of " + timeText(trace, slow.typical), palette().text);
    ImGui::PopFont();
    if (story) paragraph(story->summary, palette().text);
    else if (!story_.error().empty()) paragraph("The explanation failed: " + story_.error(), palette().critical);
    else mutedText("Following the chain of causes…");
    if (story && !story->doubts.empty())
    {
        std::string why = "Inconclusive.";
        for (const std::string& doubt : story->doubts) why += " " + doubt;
        warningBanner("doubts", why, false);
    }

    if (story)
        for (size_t i = 0; i < story->notes.size(); ++i)
        {
            ImGui::PushID((int)i);
            warningBanner("note", "Meanwhile: " + story->notes[i], false);
            ImGui::PopID();
        }

    ImGui::Dummy({ 0, px(10) });
    drawBreakdown(trace, partsOf(trace, slow, context.names()));
    if (!story) return;
    for (size_t i = 0; i < story->causes.size(); ++i)
    {
        ImGui::PushID((int)i);
        ImGui::Dummy({ 0, px(i ? 6.0f : 12.0f) });
        drawCause(context, slow, story->causes[i], i == 0);
        ImGui::PopID();
    }
}

void StutterDetails::drawCause(ViewContext& context, const SlowFrame& slow, const CauseStory& cause, bool main)
{
    if (main) heading("Why: " + cause.title);
    else if (!disclosure("cause", "Also: " + cause.title, palette().text)) return;
    if (!cause.meaning.empty()) paragraph(cause.meaning, palette().text);
    paragraph(cause.summary, palette().muted);
    if (!cause.split.empty()) paragraph(cause.split, palette().text);
    if (!cause.recognized.empty()) paragraph(cause.recognized, palette().text);
    if (!cause.work.empty()) paragraph(cause.work, palette().text);
    for (size_t i = 0; i < cause.steps.size(); ++i)
    {
        ImGui::PushID((int)i);
        drawStep(context, slow, cause.steps[i], i + 1 == cause.steps.size());
        ImGui::PopID();
    }
    drawFunctions(context, cause);
    // The place in the code where the frame was stopped comes last, because few users need it.
    for (size_t i = 0; i < cause.steps.size(); ++i)
    {
        const StoryStep& step = cause.steps[i];
        if (step.waitedIn.empty()) continue;
        ImGui::PushID((int)(cause.steps.size() + i));
        const std::string label = cause.steps.size() > 1 ? std::format("Where the thread of step {} was waiting", i + 1) : "Where it was waiting";
        if (disclosure("stack", label, palette().muted, main && i == 0 && !std::ranges::all_of(step.waitedIn, isSystemFunction))) drawStack(step.waitedIn);
        ImGui::PopID();
    }
}

void StutterDetails::drawStep(ViewContext& context, const SlowFrame& slow, const StoryStep& step, bool last)
{
    const Trace& trace = context.trace();
    const float dot = px(3.5f), indent = px(18), pad = px(5);
    const float width = ImGui::GetContentRegionAvail().x, wrap = std::max(px(60), width - indent - pad);
    std::string detail = formatTime(trace, step.t0);
    if (!step.detail.empty()) detail += " · " + step.detail;
    const ImVec2 textSize = ImGui::CalcTextSize(step.text.data(), step.text.data() + step.text.size(), false, wrap);
    const ImVec2 detailSize = ImGui::CalcTextSize(detail.data(), detail.data() + detail.size(), false, wrap);
    const float height = textSize.y + detailSize.y + pad * 2;

    const TimeRange range{ step.t0, step.t1 };
    const bool selected = context.selection().range == range && context.selection().thread == step.thread;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = actionArea("step", { width, height }), over = ImGui::IsItemHovered();
    std::string help = "Show it in the other views: selects this moment and this thread.";
    constexpr size_t kListed = 8;
    for (const StoryFile& file : step.files | std::views::take(kListed))
        help += std::format("\n{} ({} {}, {})", file.path, file.operations, file.operations == 1 ? "operation" : "operations", timeText(trace, file.ticks));
    if (step.files.size() > kListed) help += std::format("\nand {} more files", step.files.size() - kListed);
    tooltip(help);

    ImDrawList* list = ImGui::GetWindowDrawList();
    if (selected || over)
        list->AddRectFilled({ at.x - rowReach(), at.y }, { at.x + width + rowReach(), at.y + height }, selected ? withAlpha(palette().accent, over ? 0.32f : 0.24f) : palette().field, px(kFieldRounding));
    const ImVec2 center{ at.x + px(5), at.y + pad + ImGui::GetTextLineHeight() / 2 };
    if (!last) list->AddLine({ center.x, center.y + dot + px(3) }, { center.x, at.y + height + ImGui::GetStyle().ItemSpacing.y + pad + ImGui::GetTextLineHeight() / 2 - dot - px(3) }, palette().waiting, px(1));
    list->AddCircleFilled(center, dot, last ? palette().accent : palette().muted);
    list->AddText(nullptr, 0, { at.x + indent, at.y + pad }, palette().text, step.text.data(), step.text.data() + step.text.size(), wrap);
    list->AddText(nullptr, 0, { at.x + indent, at.y + pad + textSize.y }, palette().muted, detail.data(), detail.data() + detail.size(), wrap);

    if (!pressed) return;
    // The names are copied, because the report may be calculated again before the change is applied.
    std::optional<std::string> function;
    if (step.interrupt < trace.interrupts.size()) function = context.names().name(trace.interrupts[step.interrupt].routine);
    context.select([frame = slow.window.frame, range, function, thread = step.thread, cpu = step.cpu,
                       process = step.thread < trace.threads.size() ? trace.threads[step.thread].process : kNoIndex](Selection& s) {
        s.frame = frame;
        s.range = range;
        s.thread = thread != kNoIndex ? std::optional(thread) : std::nullopt;
        s.process = process != kNoIndex ? std::optional(process) : std::nullopt;
        s.cpu = cpu != kNoIndex ? std::optional(cpu) : std::nullopt;
        s.function = function;
    });
}

void StutterDetails::drawStack(const std::vector<std::string>& stack)
{
    // The top and the bottom of a stack are always the same system functions, which wait and start a
    // thread. What matters is the code of the program in between.
    auto isOwn = [](const std::string& name) { return !isSystemFunction(name); };
    auto first = std::ranges::find_if(stack, isOwn);
    auto last = std::find_if(stack.rbegin(), stack.rend(), isOwn).base();
    if (first == stack.end()) { first = stack.begin(); last = stack.end(); }
    if (last - first > kStackRows) last = first + kStackRows;
    auto summary = [](auto from, auto to, const char* what) {
        if (from == to) return;
        mutedText(std::format("{} {}", to - from, what));
        std::string all;
        for (auto it = from; it != to; ++it) all += (all.empty() ? "" : "\n") + *it;
        tooltip(all);
    };
    ImGui::Indent(px(14));
    summary(stack.begin(), first, "system functions above");
    for (auto it = first; it != last; ++it) cellText(*it);
    summary(last, stack.end(), "more below");
    ImGui::Unindent(px(14));
}

void StutterDetails::drawFunctions(ViewContext& context, const CauseStory& cause)
{
    if (cause.functions.empty()) return;
    ImGui::Dummy({ 0, px(2) });
    mutedText("Functions running meanwhile");
    tooltip(formatCount(cause.samples) + (cause.samples == 1 ? " sample was taken during this time." : " samples were taken during this time."));
    if (!ImGui::BeginTable("functions", 2, ImGuiTableFlags_SizingFixedFit)) return;
    setupColumn("Function", 0);
    setupColumn("Share", 180, kNumeric);
    for (uint32_t i = 0; i < cause.functions.size(); ++i)
    {
        const HotFunction& function = cause.functions[i];
        const bool selected = context.selection().function == function.name;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (selectableRow(i, selected))
            context.select([name = function.name, selected](Selection& s) { s.function = selected ? std::nullopt : std::optional(name); });
        cellText(function.name);
        ImGui::TableNextColumn();
        const double share = (double)function.samples / (double)cause.samples;
        cellBar(share, palette().heat, std::format("{:.0f}%", 100 * share));
    }
    ImGui::EndTable();
}
}

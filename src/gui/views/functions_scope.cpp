#include "gui/views/functions_scope.h"
#include "analysis/culprit_names.h"
#include "analysis/process_label.h"
#include "base/text.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr uint32_t kIdlePid = 0;
constexpr size_t kReliableSamples = 200;        // with this many, the margin is 7 points or less
constexpr double kFullySampled = 0.5;           // below this the samples do not represent the process
constexpr double kUpdatingDelay = 0.15;         // seconds; with faster results the notice would only flicker

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

std::string lowered(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), lower);
    return out;
}

CodeKind classify(std::string_view path, std::string_view file)
{
    if (file == "ntoskrnl.exe" || file == "hal.dll" || file.starts_with("win32k")) return CodeKind::Kernel;
    // The user mode part of a graphics driver is in the driver store.
    if (file.ends_with(".sys") || path.contains("\\driverstore\\")) return CodeKind::Driver;
    if (path.contains("\\windows\\") || path.starts_with("\\systemroot\\")) return CodeKind::Windows;
    return CodeKind::Program;
}
}

Scope scopeOf(const Selection& selection)
{
    return { selection.range, selection.process, selection.thread, selection.cpu };
}

TimeRange eventLimits(const Trace& trace, TimeRange range)
{
    return { range.t0 <= trace.start ? INT64_MIN : range.t0, range.t1 >= trace.end ? INT64_MAX : range.t1 };
}

std::vector<uint32_t> samplesIn(const Trace& trace, const Scope& scope, std::stop_token stop)
{
    std::vector<uint32_t> out;
    const TimeRange limits = eventLimits(trace, scope.range);
    for (uint32_t i = 0; i < trace.samples.size(); ++i)
    {
        if (i % 65536 == 0 && stop.stop_requested()) return {};
        const Sample& sample = trace.samples[i];
        if (sample.time < limits.t0 || sample.time >= limits.t1) continue;
        if (scope.cpu && sample.cpu != *scope.cpu) continue;
        if (scope.thread && sample.thread != *scope.thread) continue;
        const uint32_t process = trace.threads[sample.thread].process;
        if (scope.process ? process != *scope.process : !scope.thread && !sample.inInterrupt && trace.processes[process].pid == kIdlePid) continue;
        out.push_back(i);
    }
    return out;
}

std::string describeRange(const Trace& trace, TimeRange range)
{
    if (range.t0 <= trace.start && range.t1 >= trace.end) return "whole capture, " + formatDuration(trace, trace.end - trace.start);
    const double t0 = trace.ms(range.t0 - trace.start) / 1000, t1 = trace.ms(range.t1 - trace.start) / 1000;
    // As many decimals as needed to tell both ends apart.
    const int decimals = std::clamp((int)std::ceil(-std::log10(std::max(t1 - t0, 1e-7))) + 1, 1, 6);
    return std::format("{:.{}f}–{:.{}f} s", t0, decimals, t1, decimals);
}

std::string describeScope(const Trace& trace, const Scope& scope)
{
    std::string out;
    if (scope.process && *scope.process < trace.processes.size()) out = processLabel(trace.processes[*scope.process]);
    if (scope.thread && *scope.thread < trace.threads.size())
    {
        const Thread& thread = trace.threads[*scope.thread];
        if (out.empty()) out = processLabel(trace.processes[thread.process]);
        out += " · thread " + (thread.name.empty() ? threadLabel(trace, *scope.thread) : std::to_string(thread.tid) + " " + thread.name);
    }
    if (out.empty()) out = "All processes";
    if (scope.cpu) out += " · CPU " + std::to_string(*scope.cpu);
    return out + " · " + describeRange(trace, scope.range);
}

std::optional<Notice> fewSamplesNotice(size_t samples)
{
    if (!samples || samples >= kReliableSamples) return {};
    const int margin = (int)std::ceil(100 / std::sqrt((double)samples));
    if (margin >= 50) return Notice{ "Too few samples to trust the shares", "Widen the time range or remove a filter: with this few samples the shares are little more than chance." };
    return Notice{ std::format("Few samples: ±{} points", margin),
        std::format("With {} samples a share can be off by up to about {} percentage points. Widen the time range or remove a filter to be sure.", samples, margin) };
}

std::optional<Notice> unsampledNotice(const Trace& trace, const CpuUsage& usage, const Scope& scope)
{
    if (!scope.process) return {};
    auto found = std::ranges::find(usage.processes, *scope.process, &ProcessUsage::process);
    if (found == usage.processes.end() || found->samples.empty()) return {};
    const double ratio = found->sampledRatio(trace);
    if (ratio >= kFullySampled) return {};
    return Notice{ std::format("Only {:.0f}% of its CPU time was sampled", ratio * 100),
        "The process ran much longer than its samples add up to, which is normal in virtual machines: their inner work cannot be seen from outside. The shares only describe the part that was sampled." };
}

void ScopeHeader::draw(ViewContext& context, const std::string& scope, const std::vector<Notice>& notices, bool updating,
    const std::function<void()>& controls)
{
    // Says that it is updating only if the result takes a while.
    if (!updating) updatingSince_ = -1;
    else if (updatingSince_ < 0) updatingSince_ = ImGui::GetTime();
    const bool showUpdating = updating && ImGui::GetTime() - updatingSince_ >= kUpdatingDelay;
    if (updating) context.animate();

    auto widthOf = [](std::string_view value) { return ImGui::CalcTextSize(value.data(), value.data() + value.size()).x; };
    const float gap = px(16), available = ImGui::GetContentRegionAvail().x, left = ImGui::GetCursorPosX();
    float extras = showUpdating ? widthOf("Updating…") + gap : 0;
    for (const Notice& notice : notices) extras += (notice.warning ? warningTextWidth(notice.text) : widthOf(notice.text)) + gap;
    // The program is brighter than the rest of the scope.
    const std::string_view all = scope, whose = all.substr(0, all.find(" · ")), rest = all.substr(whose.size());
    ImGui::PushFont(fonts().strong, 0);
    const float whoseWidth = widthOf(whose);
    ImGui::PopFont();
    const float scopeWidth = whoseWidth + widthOf(rest);
    const bool together = controls && scopeWidth + extras + gap + controlsWidth_ <= available;

    ImGui::AlignTextToFramePadding();
    const float room = (together ? available - controlsWidth_ - gap : available) - extras;
    const bool whole = scopeWidth <= room;
    if (whole || room > px(40))
    {
        const ImVec2 at = { ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + ImGui::GetStyle().FramePadding.y };
        const float taken = whole ? std::ceil(scopeWidth) + 1 : room;
        ImGui::PushFont(fonts().strong, 0);
        clippedText(ImGui::GetWindowDrawList(), at, std::min(whoseWidth + 1, taken), palette().text, whose);
        ImGui::PopFont();
        clippedText(ImGui::GetWindowDrawList(), { at.x + whoseWidth, at.y }, taken - whoseWidth, palette().muted, rest);
        ImGui::Dummy({ taken, ImGui::GetTextLineHeight() });
        if (!whole) tooltip(scope);
    }
    for (const Notice& notice : notices)
    {
        ImGui::SameLine(0, gap);
        if (notice.warning) warningText(notice.text);
        else mutedText(notice.text);
        explained(notice.detail);
    }
    if (showUpdating)
    {
        ImGui::SameLine(0, gap);
        mutedText("Updating…");
    }
    if (!controls) return;
    if (together) ImGui::SameLine(left + available - controlsWidth_);
    ImGui::BeginGroup();
    controls();
    ImGui::EndGroup();
    // The width of the controls is only known after drawing them, so a change applies to the next frame.
    if (float width = ImGui::GetItemRectSize().x; std::abs(width - controlsWidth_) > 0.5f)
    {
        controlsWidth_ = width;
        context.animate();
    }
}

int segmented(const char* id, int current, std::initializer_list<std::pair<const char*, const char*>> labelsAndHelp)
{
    // The selected one is underlined, like the tabs.
    ImGui::PushID(id);
    int index = 0, chosen = current;
    for (const auto& [label, help] : labelsAndHelp)
    {
        if (index) ImGui::SameLine(0, 0);
        const bool active = index == current, first = !index, last = index + 1 == (int)labelsAndHelp.size();
        const ImVec2 at = ImGui::GetCursorScreenPos(), size{ ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2, ImGui::GetFrameHeight() };
        const ImVec2 end{ at.x + size.x, at.y + size.y };
        if (actionArea(label, size)) chosen = index;
        const bool over = ImGui::IsItemHovered();
        ImDrawList* list = ImGui::GetWindowDrawList();
        const float inset = px(2), corner = px(kFieldRounding);
        list->AddRectFilled(at, end, palette().panel, corner, (first ? ImDrawFlags_RoundLeft : 0) | (last ? ImDrawFlags_RoundRight : 0) | (first || last ? 0 : ImDrawFlags_RoundNone));
        if (active) list->AddRectFilled({ at.x + inset, at.y + inset }, { end.x - inset, end.y - inset }, palette().fieldPressed, corner - inset / 2);
        list->AddText({ at.x + ImGui::GetStyle().FramePadding.x, at.y + ImGui::GetStyle().FramePadding.y }, active || over ? palette().text : palette().muted, label);
        tooltip(help);
        ++index;
    }
    ImGui::PopID();
    return chosen;
}

namespace
{
constexpr float kWarningIcon = 20;              // px at 96 DPI, including the space after it
}

float warningTextWidth(std::string_view value) { return px(kWarningIcon) + ImGui::CalcTextSize(value.data(), value.data() + value.size()).x; }

void warningText(std::string_view value)
{
    ImGui::BeginGroup();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    drawIcon(ImGui::GetWindowDrawList(), { at.x + px(7), at.y + ImGui::GetFrameHeight() / 2 }, Icon::Warning, palette().warning);
    ImGui::Dummy({ px(kWarningIcon), ImGui::GetTextLineHeight() });
    ImGui::SameLine(0, 0);
    ImGui::AlignTextToFramePadding();
    coloredText(palette().warning, value);
    ImGui::EndGroup();
}

void toolbarGap()
{
    ImGui::SameLine(0, 0);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float middle = std::floor(at.x + px(kToolbarGap) / 2), height = ImGui::GetFrameHeight(), inset = std::round(px(7));
    ImGui::GetWindowDrawList()->AddRectFilled({ middle, at.y + inset }, { middle + 1, at.y + height - inset }, palette().grid);
    ImGui::Dummy({ px(kToolbarGap), height });
    ImGui::SameLine(0, 0);
}

bool searchBox(const char* id, const char* hint, std::string& value, float width)
{
    // A fixed size is enough for a search, and limits what can be pasted.
    char buffer[256];
    const size_t length = std::min(value.size(), sizeof(buffer) - 1);
    value.copy(buffer, length);
    buffer[length] = 0;
    ImGui::SetNextItemWidth(width);
    ImGui::SetNextItemShortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_Tooltip);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(28), ImGui::GetStyle().FramePadding.y });
    const bool changed = ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer), ImGuiInputTextFlags_EscapeClearsAll);
    ImGui::PopStyleVar();
    drawIcon(ImGui::GetWindowDrawList(), { at.x + px(15), at.y + height / 2 }, Icon::Search, palette().muted);
    if (!changed) return false;
    value = buffer;
    return true;
}

ImU32 kindColor(CodeKind kind)
{
    // The game and the drivers have the same colors as in the causes of slow frames. The others must not match a cause: a green one would look like the graphics card.
    const Palette& p = palette();
    switch (kind)
    {
    case CodeKind::Program: return p.running;
    case CodeKind::Windows: return p.process[1];
    case CodeKind::Driver: return p.interrupt;
    case CodeKind::Kernel: return p.process[2];
    default: return p.waiting;
    }
}

const char* kindLabel(CodeKind kind)
{
    switch (kind)
    {
    case CodeKind::Program: return "Game or app";
    case CodeKind::Windows: return "Windows";
    case CodeKind::Driver: return "Drivers";
    case CodeKind::Kernel: return "Kernel";
    default: return "No module";
    }
}

void kindSwatch(CodeKind kind)
{
    const float side = px(8), line = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    at.y = std::round(at.y + (line - side) / 2);
    ImGui::GetWindowDrawList()->AddRectFilled(at, { at.x + side, at.y + side }, kindColor(kind), px(2));
    ImGui::Dummy({ side, line });
    ImGui::SameLine(0, px(6));
}

CodeKinds::CodeKinds(const Trace& trace)
{
    for (const Module& module : trace.modules)
    {
        std::string file = narrow(fileNameOf(module.path));
        CodeKind kind = classify(lowered(narrow(module.path)), lowered(file));
        byModule_.try_emplace(std::move(file), kind);
    }
}

CodeKind CodeKinds::of(std::string_view function) const
{
    if (function.starts_with("?!kernel")) return CodeKind::Kernel;
    const std::string_view module = splitName(function).module;
    if (module == kManagedModule) return CodeKind::Program;
    auto found = byModule_.find(std::string(module));
    return found == byModule_.end() ? CodeKind::Unknown : found->second;
}

FunctionName splitName(std::string_view function)
{
    const size_t at = function.find('!');
    if (at == std::string_view::npos || at + 1 == function.size()) return { {}, function };
    // "?" stands for code outside any module.
    return { function.starts_with("?!") ? std::string_view() : function.substr(0, at), function.substr(at + 1) };
}

std::string shortName(std::string_view function)
{
    constexpr std::string_view kAnonymous = "(anonymous)::";
    std::string out(splitName(function).name);
    for (size_t at; (at = out.find(kAnonymous)) != std::string::npos;) out.erase(at, kAnonymous.size());
    return out;
}

void drawFunctionName(std::string_view label, std::string_view module)
{
    const float space = ImGui::GetContentRegionAvail().x, width = ImGui::CalcTextSize(label.data(), label.data() + label.size()).x;
    cellText(label);
    if (module.empty() || width + px(60) > space) return;
    ImGui::SameLine(0, px(10));
    ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
    cellText(module);
    ImGui::PopStyleColor();
}

TextMatcher::TextMatcher(std::string_view query)
{
    const std::string all = lowered(query);
    for (size_t at = 0; at < all.size();)
    {
        size_t end = std::min(all.find(' ', at), all.size());
        if (end > at) words_.push_back(all.substr(at, end - at));
        at = end + 1;
    }
}

bool TextMatcher::matches(std::string_view text) const
{
    return std::ranges::all_of(words_, [&](const std::string& word) {
        return !std::ranges::search(text, word, [](char a, char b) { return lower(a) == b; }).empty();
    });
}
}

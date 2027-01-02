#include "gui/quick_open.h"
#include "analysis/culprit_names.h"
#include "analysis/function_costs.h"
#include "analysis/process_label.h"
#include "base/text.h"
#include "gui/view.h"
#include "gui/views/code_link.h"
#include "gui/widgets.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <ranges>
#include <unordered_map>

namespace kprof::gui
{
namespace
{
constexpr size_t kMaxResults = 100, kVisibleRows = 13;       // rows: enough for all the views
constexpr float kRowInset = 8, kNameInset = 32;             // from the edge of a row to its mark, and to its name

const char* kindName(QuickItem::Kind kind)
{
    switch (kind)
    {
    case QuickItem::Kind::Function: return "Function";
    case QuickItem::Kind::Thread: return "Thread";
    case QuickItem::Kind::Process: return "Process";
    case QuickItem::Kind::View: return "View";
    default: return "Module";
    }
}

bool sameLetter(char a, char b)
{
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    return lower(a) == lower(b);
}
}

std::vector<QuickItem> viewItems()
{
    std::vector<QuickItem> items;
    for (const RegisteredView& view : registeredViews())
    {
        // The id is also searched, so that "interrupts" finds "DPC and ISR".
        items.push_back({ .kind = QuickItem::Kind::View, .name = std::string(view.info.title) + " " + view.info.id, .label = view.info.title,
            .detail = view.info.advanced ? view.info.advanced : "", .index = (uint32_t)items.size() });
    }
    return items;
}

std::vector<QuickItem> buildQuickItems(const AnalysisContext& context, std::stop_token stop)
{
    const Trace& trace = context.trace();
    const CodeKinds kinds(trace);
    std::vector<QuickItem> items = viewItems();
    std::unordered_map<std::string, size_t> functions;
    struct ModuleUse { uint64_t self = 0; std::vector<uint32_t> processes; };
    std::map<std::string, ModuleUse> modules;
    const double capacity = (double)std::max<int64_t>(context.usage().capacity, 1);

    // By process, to know whether a function has samples in the selected one.
    std::vector<std::vector<uint32_t>> samples(trace.processes.size());
    for (uint32_t i = 0; i < trace.samples.size(); ++i)
    {
        const uint32_t process = trace.threads[trace.samples[i].thread].process;
        if (trace.processes[process].pid || trace.samples[i].inInterrupt) samples[process].push_back(i);
    }
    for (uint32_t process = 0; process < samples.size(); ++process)
        for (const FunctionCost& cost : functionCosts(trace, samples[process], context.names(), stop))
        {
            const auto [known, added] = functions.try_emplace(cost.name, items.size());
            if (added)
            {
                const FunctionName name = splitName(cost.name);
                items.push_back({ .kind = QuickItem::Kind::Function, .name = cost.name, .label = shortName(cost.name), .detail = std::string(name.module), .code = kinds.of(cost.name) });
            }
            items[known->second].weight += cost.total;
            items[known->second].processes.push_back(process);
            ModuleUse& use = modules[std::string(splitName(cost.name).module)];
            use.self += cost.self;
            if (use.processes.empty() || use.processes.back() != process) use.processes.push_back(process);
        }
    if (stop.stop_requested()) return {};
    const double sampled = (double)std::max<size_t>(trace.samples.size(), 1);
    for (QuickItem& item : items | std::views::drop(registeredViews().size())) item.share = (double)item.weight / sampled;
    for (const auto& [name, use] : modules)
        if (!name.empty()) items.push_back({ .kind = QuickItem::Kind::Module, .name = name, .label = name, .weight = use.self, .share = (double)use.self / sampled, .code = kinds.of(name + "!x"), .processes = use.processes });

    for (const ProcessUsage& usage : context.usage().processes)
    {
        const Process& process = trace.processes[usage.process];
        const std::string name = processLabelWithPid(process);
        items.push_back({ .kind = QuickItem::Kind::Process, .name = name, .label = name, .index = usage.process, .weight = (uint64_t)std::max<int64_t>(usage.running, 0), .share = (double)usage.running / capacity });
        for (uint32_t t : usage.threads)
        {
            const Thread& thread = trace.threads[t];
            const std::string label = thread.name.empty() ? "Thread " + threadLabel(trace, t) : thread.name + " " + std::to_string(thread.tid);
            items.push_back({ .kind = QuickItem::Kind::Thread, .name = label + " " + name, .label = label, .detail = name, .index = t,
                .weight = (uint64_t)std::max<int64_t>(thread.running, 0), .share = (double)thread.running / capacity });
        }
    }
    return items;
}

std::vector<uint32_t> searchItems(const std::vector<QuickItem>& items, std::string_view text, size_t limit)
{
    const TextMatcher matcher(text);
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (matcher.empty()) return {};
    struct Match { uint32_t item; int rank; };
    std::vector<Match> found;
    for (uint32_t i = 0; i < items.size(); ++i)
    {
        const QuickItem& item = items[i];
        if (!matcher.matches(item.name)) continue;
        // An exact name goes first, and then the names that start with the text.
        const bool starts = item.label.size() >= text.size() && std::equal(text.begin(), text.end(), item.label.begin(), sameLetter);
        const bool whole = (starts && item.label.size() == text.size()) || equalsNoCase(item.name, text);
        found.push_back({ i, whole ? 0 : starts ? 1 : 2 });
    }
    // Processes and modules are few, and would be lost among their own functions. Views go after the matches that take
    // a noticeable time, and before the many functions that hardly ran.
    auto group = [&](const Match& m) {
        const QuickItem& item = items[m.item];
        if (item.kind == QuickItem::Kind::Process || item.kind == QuickItem::Kind::Module) return 0;
        return item.share >= kWorthColor ? 1 : item.kind == QuickItem::Kind::View ? 2 : 3;
    };
    auto key = [&](const Match& m) { return std::tuple(m.rank, group(m), -items[m.item].share, m.item); };
    const size_t count = std::min(limit, found.size());
    std::ranges::partial_sort(found, found.begin() + (ptrdiff_t)count, {}, key);
    std::vector<uint32_t> out;
    for (size_t i = 0; i < count; ++i) out.push_back(found[i].item);
    return out;
}

void QuickOpen::open(std::string text)
{
    text_ = std::move(text);
    ++revision_;
    open_ = appearing_ = true;
}

QuickOpen::Destination QuickOpen::go(const QuickItem& item, SelectionHistory& selection)
{
    // Removes the limits of the selection that would hide what was chosen.
    auto uncover = [processes = item.processes](Selection& s) {
        s.thread.reset();
        s.cpu.reset();
        if (s.process && !std::ranges::contains(processes, *s.process)) s.process.reset();
    };
    switch (item.kind)
    {
    case QuickItem::Kind::View: return { registeredViews()[item.index].info.id, {} };
    case QuickItem::Kind::Function:
        selection.change([uncover, name = item.name](Selection& s) { uncover(s); s.function = name; });
        return { kCodeView, {} };
    case QuickItem::Kind::Thread:
    case QuickItem::Kind::Process:
        selection.change([index = item.index, thread = item.kind == QuickItem::Kind::Thread](Selection& s) {
            s.process = index;
            s.thread.reset();
            if (thread) s.thread = index;
            s.cpu.reset();
        });
        return { "timeline", {} };
    default:
        selection.change(uncover);
        return { kFunctionsView, item.name };
    }
}

std::optional<QuickOpen::Destination> QuickOpen::draw(Document& document, SelectionHistory& selection)
{
    if (!open_) return {};
    const auto* named = items_.get(document, 0, UsesNames::Yes, [](const AnalysisContext& c, std::stop_token stop) { return buildQuickItems(c, stop); });
    // The views are there until the rest is ready. The full list also starts with them, so the rows do not change.
    static const std::vector<QuickItem> views = viewItems();
    const std::vector<QuickItem>& items = named ? *named : views;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::min(px(680), viewport->WorkSize.x - px(40));
    ImGui::SetNextWindowPos({ viewport->GetCenter().x, viewport->WorkPos.y + px(24) }, ImGuiCond_Always, { 0.5f, 0 });
    ImGui::SetNextWindowSize({ std::floor(width), 0 });
    if (appearing_) ImGui::SetNextWindowFocus();
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, palette().raised);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(kPanelRounding));
    std::optional<uint32_t> chosen;
    const bool visible = ImGui::Begin("##quick", nullptr, kFlags);
    if (visible)
    {
        if (appearing_) ImGui::SetKeyboardFocusHere();
        // Handled before the text box, which would take the keys.
        const int count = (int)matches_.size();
        int step = 0;
        if (ImGui::Shortcut(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat | ImGuiInputFlags_RouteOverActive | ImGuiInputFlags_RouteGlobal)) step = 1;
        if (ImGui::Shortcut(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat | ImGuiInputFlags_RouteOverActive | ImGuiInputFlags_RouteGlobal)) step = -1;
        if (step && count) { current_ = (size_t)(((int)current_ + step + count) % count); moved_ = true; }

        char buffer[256];
        buffer[text_.copy(buffer, sizeof(buffer) - 1)] = 0;
        // The text box takes the whole line, without a frame: it always has the focus.
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemWidth(-1);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(kNameInset), px(7) });
        for (ImGuiCol color : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_NavCursor }) ImGui::PushStyleColor(color, 0u);
        const bool entered = ImGui::InputTextWithHint("##text", "View, function, thread, process or module", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar();
        drawIcon(ImGui::GetWindowDrawList(), { at.x + px(kRowInset) + px(6), (at.y + ImGui::GetItemRectMax().y) / 2 }, Icon::Search, palette().muted);
        if (text_ != buffer) { text_ = buffer; ++revision_; }

        if (matchesFor_ != std::pair(items_.generation(), revision_))
        {
            // Only goes back to the first row when the text changes, and not when more symbols arrive.
            if (matchesFor_.second != revision_) current_ = 0;
            matchesFor_ = { items_.generation(), revision_ };
            matches_ = searchItems(items, text_, kMaxResults);
            // While nothing has been typed, it lists the views.
            if (TextMatcher(text_).empty())
                for (uint32_t i = 0; i < views.size(); ++i) matches_.push_back(i);
            current_ = std::min(current_, matches_.empty() ? 0 : matches_.size() - 1);
        }
        if (entered && current_ < matches_.size()) chosen = matches_[current_];
        drawResults(items, named != nullptr, chosen);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) || (!appearing_ && !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) open_ = false;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    appearing_ = false;
    if (!chosen) return {};
    open_ = false;
    return go(items[*chosen], selection);
}

void QuickOpen::drawResults(const std::vector<QuickItem>& items, bool named, std::optional<uint32_t>& chosen)
{
    auto note = [](std::string_view value) {
        ImGui::Dummy({ 0, 0 });
        ImGui::Indent(px(kRowInset));
        wrapped(palette().muted, value);
        ImGui::Unindent(px(kRowInset));
    };
    hairline();
    if (!matches_.empty()) drawRows(items, chosen);
    if (!named) note(items_.error().empty() ? "Reading names…" : items_.error());
    else if (matches_.empty()) note("Nothing with that name used the CPU in this capture.");
    hairline();
    ImGui::Indent(px(kRowInset));
    if (TextMatcher(text_).empty()) wrapped(palette().muted, "Write part of a name. Several words can go in any order.", kSmallSize);
    else wrapped(palette().muted, "Enter opens a view, the code of a function, the timeline of a thread or process, or the functions of a module. The share is of the CPU time.", kSmallSize);
    ImGui::Unindent(px(kRowInset));
}

void QuickOpen::drawRows(const std::vector<QuickItem>& items, std::optional<uint32_t>& chosen)
{
    const Palette& p = palette();
    const float row = ImGui::GetTextLineHeight() + px(12), line = ImGui::GetTextLineHeight();
    // As many rows as fit in the window, with the line of help below them.
    const float room = ImGui::GetMainViewport()->WorkSize.y - (ImGui::GetCursorPosY() + px(24 + 60));
    const size_t rows = std::min(matches_.size(), (size_t)std::clamp(room / row, 3.0f, (float)kVisibleRows));
    if (ImGui::BeginChild("results", { 0, row * (float)rows }, ImGuiChildFlags_NavFlattened))
    {
        ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0);
        const float share = ImGui::CalcTextSize("100.00%").x, kind = ImGui::CalcTextSize("Function").x;
        ImGuiListClipper clipper;
        clipper.Begin((int)matches_.size(), row);
        if (moved_) clipper.IncludeItemByIndex((int)current_);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const QuickItem& item = items[matches_[(size_t)i]];
                const bool current = (size_t)i == current_;
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float width = ImGui::GetContentRegionAvail().x;
                ImGui::PushID(i);
                if (ImGui::InvisibleButton("##item", { width, row })) chosen = matches_[(size_t)i];
                ImGui::PopID();
                if (current && std::exchange(moved_, false)) ImGui::ScrollToItem();
                ImDrawList* list = ImGui::GetWindowDrawList();
                if (current || ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride)) list->AddRectFilled(at, { at.x + width, at.y + row }, current ? withAlpha(p.accent, 0.28f) : p.field, px(kFieldRounding));

                const float y = at.y + (row - line) / 2, name = at.x + px(kNameInset), shareRight = at.x + width - px(kRowInset), kindLeft = shareRight - share - px(20) - kind;
                if (item.kind == QuickItem::Kind::Function || item.kind == QuickItem::Kind::Module)
                {
                    const float side = px(8), left = at.x + px(kRowInset) + px(2), top = std::round(at.y + (row - side) / 2);
                    list->AddRectFilled({ left, top }, { left + side, top + side }, kindColor(item.code), px(2));
                }
                const float space = kindLeft - px(12) - name, nameWidth = std::min(ImGui::CalcTextSize(item.label.c_str()).x + 1, space);
                clippedText(list, { name, y }, nameWidth, p.text, item.label);
                clippedText(list, { name + nameWidth + px(10), y }, space - nameWidth - px(10), p.muted, item.detail);
                clippedText(list, { kindLeft, y }, kind + 1, p.muted, kindName(item.kind));
                if (item.kind == QuickItem::Kind::View) continue;
                const std::string figure = formatPercent(item.share, 1);
                clippedText(list, { shareRight - ImGui::CalcTextSize(figure.c_str()).x, y }, share + 1, p.muted, figure);
            }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
}
}

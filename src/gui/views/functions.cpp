#include "analysis/function_costs.h"
#include "gui/views/calltree_data.h"
#include "gui/views/code_link.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_data.h"
#include "gui/views/table_text.h"

#include <algorithm>
#include <format>

// The Functions view: functions by CPU time and, for the selected one, its callers and what it calls. Also the CPU time by module.
namespace kprof::gui
{
namespace
{
constexpr float kRoomForTimes = 720;            // px at 96 DPI; below this only the shares are shown, to leave space for the names

class FunctionsView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        const Scope scope = scopeOf(context.selection());
        const Costs* costs = costs_.get(context.document(), scope, UsesNames::Yes, [scope](const AnalysisContext& c, std::stop_token stop) { return calculate(c, scope, stop); });
        const By by = by_;
        const Modules* modules = by == By::Module ? modules_.get(context.document(), scope, UsesNames::No, [scope](const AnalysisContext& c, std::stop_token stop) { return addModules(c, scope, stop); }) : nullptr;

        // While a range is dragged the previous result is still on screen, so the title describes the scope of that result.
        std::string title = describeScope(trace, costs ? costs->scope : scope);
        std::vector<Notice> notices;
        if (costs)
        {
            title += " · " + formatCount(costs->samples) + (costs->samples == 1 ? " sample" : " samples");
            if (auto notice = fewSamplesNotice(costs->samples)) notices.push_back(std::move(*notice));
            if (auto notice = unsampledNotice(trace, context.usage(), costs->scope)) notices.push_back(std::move(*notice));
        }
        header_.draw(context, title, notices, costs_.stale(), [&] { drawControls(context, costs, modules); });
        if (by != by_) { context.animate(); return; }
        if (!costs)
        {
            if (costs_.error().empty()) emptyState("Calculating…", "Adding up samples by function.");
            else emptyState("Calculation failed", costs_.error());
            return;
        }
        if (!costs->samples)
        {
            emptyState("No samples here", "Nothing in the selection used the CPU long enough to be sampled. Widen the time range or remove a filter.");
            return;
        }
        if (by == By::Module)
        {
            if (modules) drawModules(context, *modules);
            else if (modules_.error().empty()) emptyState("Calculating…", "Adding up samples by module.");
            else emptyState("Calculation failed", modules_.error());
            return;
        }

        const bool detail = context.selection().function.has_value();
        const ImVec2 space = ImGui::GetContentRegionAvail();
        const float gap = px(16);
        // The details go below in a narrow and tall view, and beside the table otherwise, which also works in a
        // short panel.
        const bool below = space.x < px(860) && space.y > px(420);
        ImVec2 size;
        if (detail && below) size.y = space.y * 0.58f;
        if (detail && !below) size.x = space.x - std::clamp(space.x * 0.34f, px(340), px(560)) - gap;
        if (ImGui::BeginChild("functions", size, ImGuiChildFlags_NavFlattened)) drawFunctions(context, *costs);
        ImGui::EndChild();
        if (!detail) return;
        if (!below) ImGui::SameLine(0, gap);
        if (beginPanel("neighbors", ImGui::GetContentRegionAvail())) drawNeighbors(context);
        endPanel();
    }

    void find(const std::string& text) override { showFunctions(text); }

private:
    enum class By : uint8_t { Function, Module };
    struct Costs
    {
        std::vector<FunctionCost> functions;
        std::vector<CodeKind> kinds;            // parallel to functions
        size_t samples = 0;
        Scope scope;
    };
    struct Modules
    {
        std::vector<ModuleCost> costs;
        size_t samples = 0;
        Scope scope;
    };
    // One of the two tables: which of its rows are shown and in what order.
    struct Listing
    {
        std::string filter;
        uint64_t revision = 0;                      // of the filter
        std::pair<uint64_t, uint64_t> shownFor;     // generation and filter revision
        std::vector<uint32_t> shown;                // positions in the costs that pass the filter
        RowOrder order;
        bool copy = false;                          // the button is drawn before the order of the rows is known

        // The positions in `shown` are only valid for the generation they were made from.
        template <class NameOf> void apply(uint64_t generation, size_t count, NameOf nameOf)
        {
            if (shownFor == std::pair(generation, revision)) return;
            shownFor = { generation, revision };
            const TextMatcher matcher(filter);
            shown.clear();
            for (uint32_t i = 0; i < count; ++i)
                if (matcher.matches(nameOf(i))) shown.push_back(i);
        }
        uint64_t version() const { return shownFor.first << 24 | (revision & 0xFFFFFF); }
    };
    // The other figure decides ties.
    template <class Cost> static std::partial_ordering byTotal(const Cost& a, const Cost& b) { return std::pair(a.total, a.self) <=> std::pair(b.total, b.self); }
    template <class Cost> static std::partial_ordering bySelf(const Cost& a, const Cost& b) { return std::pair(a.self, a.total) <=> std::pair(b.self, b.total); }

    static Costs calculate(const AnalysisContext& c, const Scope& scope, std::stop_token stop)
    {
        const std::vector<uint32_t> samples = samplesIn(c.trace(), scope, stop);
        Costs out{ .functions = functionCosts(c.trace(), samples, c.names(), stop), .samples = samples.size(), .scope = scope };
        const CodeKinds kinds(c.trace());
        for (const FunctionCost& f : out.functions) out.kinds.push_back(kinds.of(f.name));
        return out;
    }

    static Modules addModules(const AnalysisContext& c, const Scope& scope, std::stop_token stop)
    {
        const std::vector<uint32_t> samples = samplesIn(c.trace(), scope, stop);
        return { moduleCosts(c.trace(), samples, CodeKinds(c.trace()), stop), samples.size(), scope };
    }

    void showFunctions(const std::string& filter)
    {
        by_ = By::Function;
        functions_.filter = filter;
        ++functions_.revision;
    }

    void applyFilters(const Costs* costs, const Modules* modules)
    {
        if (costs) functions_.apply(costs_.generation(), costs->functions.size(), [&](uint32_t i) -> const std::string& { return costs->functions[i].name; });
        if (modules) moduleList_.apply(modules_.generation(), modules->costs.size(), [&](uint32_t i) { return moduleLabel(modules->costs[i]); });
    }

    void drawControls(ViewContext& context, const Costs* costs, const Modules* modules)
    {
        applyFilters(costs, modules);
        const bool byModule = by_ == By::Module;
        Listing& list = byModule ? moduleList_ : functions_;
        const bool ready = byModule ? modules != nullptr : costs != nullptr;
        // In a narrow view this is left out first.
        if (ready && !list.filter.empty() && ImGui::GetWindowWidth() >= px(820))
        {
            uint64_t self = 0;
            for (uint32_t i : list.shown) self += byModule ? modules->costs[i].self : costs->functions[i].self;
            const size_t count = byModule ? modules->costs.size() : costs->functions.size(), samples = byModule ? modules->samples : costs->samples;
            ImGui::AlignTextToFramePadding();
            mutedText(std::format("{} of {} · {} self", formatCount(list.shown.size()), formatCount(count), formatPercent((double)self, (double)samples)));
            tooltip(byModule ? "Modules that match, and the share of the samples that ran in them." : "Functions that match, and the share of the samples that ran in them.");
            ImGui::SameLine(0, px(12));
        }
        if (searchBox("##filter", byModule ? "Filter modules" : "Filter functions or modules", list.filter, px(250))) ++list.revision;
        ImGui::SameLine(0, px(12));
        by_ = (By)segmented("by", (int)by_, {
            { "Functions", "Each function on its own." },
            { "Modules", "The same time added up by module: the program, each library and each driver.\nSelf adds up to everything. Total counts a sample once for each module on its stack, so it does not." } });
        ImGui::SameLine(0, px(4));
        applyFilters(costs, modules);       // before the table, which uses the result
        if (copy_.draw(context, "Copy table", "Copy these rows, in this order, to paste them in a spreadsheet.", ready && !list.shown.empty())) list.copy = true;
    }

    // The same figures as in the table, but without the units, which a spreadsheet cannot read.
    static std::vector<std::string> figureTitles(const Trace& trace)
    {
        std::vector<std::string> out{ "Self %", "Total %", "Self samples", "Total samples" };
        if (!trace.mixedIntervals) out.insert(out.end(), { "Self ms", "Total ms" });
        return out;
    }
    template <class Cost> static void addFigures(const Trace& trace, std::vector<std::string>& row, const Cost& cost, size_t samples)
    {
        for (uint32_t value : { cost.self, cost.total }) row.push_back(formatPercent(value, (double)samples));
        for (uint32_t value : { cost.self, cost.total }) row.push_back(std::to_string(value));
        if (trace.mixedIntervals) return;
        for (uint32_t value : { cost.self, cost.total }) row.push_back(std::format("{:.{}f}", value * trace.sampleMs(), trace.sampleMs() < 0.5 ? 2 : 0));
    }
    template <class Cost, class NameCells> void copyTable(ViewContext& context, std::vector<std::string> header, const Listing& list, const std::vector<uint32_t>& rows,
        const std::vector<Cost>& costs, size_t samples, NameCells nameCells)
    {
        const Trace& trace = context.trace();
        header.append_range(figureTitles(trace));
        std::vector<std::vector<std::string>> cells;
        cells.reserve(rows.size());
        for (uint32_t row : rows)
        {
            const Cost& cost = costs[list.shown[row]];
            addFigures(trace, cells.emplace_back(nameCells(cost)), cost, samples);
        }
        copy_.copy(context, tableText(header, cells));
    }

    void drawFunctions(ViewContext& context, const Costs& costs)
    {
        const std::vector<uint32_t>& shown = functions_.shown;
        if (shown.empty())
        {
            emptyState("No matches", "No function in the selection contains that text.");
            return;
        }
        const Trace& trace = context.trace();
        enum Column { Name, Module, SelfShare, Self, TotalShare, Total, SelfSamples, TotalSamples, ColumnCount };
        // In a narrow view the names have priority: first the module moves next to the name, and then the
        // times are left out and only the shares stay.
        const float width = ImGui::GetContentRegionAvail().x;
        const bool narrow = width < px(800), tight = width < px(kRoomForTimes);
        const ImGuiTableColumnFlags time = kNumeric | (tight ? ImGuiTableColumnFlags_Disabled : 0);
        if (!beginTable("table", ColumnCount, 380)) return;
        setupColumn("Function", 0, ImGuiTableColumnFlags_NoHide);
        setupColumn("Module", 130, narrow ? ImGuiTableColumnFlags_Disabled : 0);
        setupColumn("Self %", 132, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Self", 80, time);
        setupColumn("Total %", 132, kNumeric);
        setupColumn("Total", 80, time);
        setupColumn("Self samples", 100, kNumeric | ImGuiTableColumnFlags_DefaultHide);
        setupColumn("Total samples", 100, kNumeric | ImGuiTableColumnFlags_DefaultHide);
        tableHeaders({
            { Module, "The file that the function is in: the program, or a library that it or Windows uses." },
            { SelfShare, kSelfShareHelp },
            { Self, kSelfHelp },
            { TotalShare, kTotalShareHelp },
            { Total, kTotalHelp },
            { SelfSamples, kSelfSamplesHelp },
            { TotalSamples, kTotalSamplesHelp } });

        const auto& rows = functions_.order.sort(shown.size(), functions_.version(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const FunctionCost &x = costs.functions[shown[a]], &y = costs.functions[shown[b]];
            std::partial_ordering order = std::partial_ordering::equivalent;
            switch (column)
            {
            case Name: return splitName(x.name).name <=> splitName(y.name).name;
            case Module: order = splitName(x.name).module <=> splitName(y.name).module; break;
            case Total: case TotalShare: case TotalSamples: return byTotal(x, y);
            default: break;
            }
            return order != 0 ? order : bySelf(x, y);
        });
        if (std::exchange(functions_.copy, false))
            copyTable(context, { "Function", "Module" }, functions_, rows, costs.functions, costs.samples, [](const FunctionCost& f) {
                return std::vector<std::string>{ shortName(f.name), std::string(splitName(f.name).module) };
            });

        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        const int reveal = rowToReveal(context, costs, rows);
        if (reveal >= 0) clipper.IncludeItemByIndex(reveal);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t index = shown[rows[(size_t)i]];
                const FunctionCost& f = costs.functions[index];
                const FunctionName name = splitName(f.name);
                const bool selected = context.selection().function == f.name;
                ImGui::TableNextRow();
                // The selected row has its own color, and the heat would spoil it.
                if (!selected) heatRow((double)f.self / (double)costs.samples);
                ImGui::TableNextColumn();
                if (selectableRow(index, selected) && !endsDoubleClick())
                {
                    revealed_ = selected ? std::nullopt : std::optional(f.name);    // it is already in view
                    context.select([function = revealed_](Selection& s) { s.function = function; });
                }
                if (codeRowLinks(context, f.name)) revealed_ = f.name;
                if (i == reveal) ImGui::SetScrollHereY(0.35f);
                kindSwatch(costs.kinds[index]);
                drawFunctionName(shortName(f.name), narrow ? name.module : std::string_view());
                if (f.inlined)
                {
                    ImGui::SameLine(0, px(10));
                    mutedText("inlined");
                    tooltip(kInlinedHelp);
                }
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
                cellText(name.module);
                ImGui::PopStyleColor();
                drawFigures(trace, f, costs.samples);
            }
        endTable();
    }

    template <class Cost> static void drawFigures(const Trace& trace, const Cost& cost, size_t all)
    {
        for (uint32_t samples : { cost.self, cost.total })
        {
            ImGui::TableNextColumn();
            cellBar((double)samples / (double)all, palette().heat, formatPercent(samples, (double)all));
            ImGui::TableNextColumn();
            cellNumber(formatWeight(trace, TreeTime::Cpu, samples));
        }
        for (uint32_t samples : { cost.self, cost.total })
        {
            ImGui::TableNextColumn();
            cellNumber(formatCount(samples));
        }
    }

    static std::string moduleLabel(const ModuleCost& cost) { return cost.name.empty() ? kindLabel(CodeKind::Unknown) : cost.name; }

    void drawModules(ViewContext& context, const Modules& modules)
    {
        const std::vector<uint32_t>& shown = moduleList_.shown;
        if (shown.empty())
        {
            emptyState("No matches", "No module in the selection contains that text.");
            return;
        }
        const Trace& trace = context.trace();
        enum Column { Name, SelfShare, Self, TotalShare, Total, SelfSamples, TotalSamples, ColumnCount };
        const ImGuiTableColumnFlags time = kNumeric | (ImGui::GetContentRegionAvail().x < px(kRoomForTimes) ? ImGuiTableColumnFlags_Disabled : 0);
        if (!beginTable("modules", ColumnCount, 380)) return;
        setupColumn("Module", 0, ImGuiTableColumnFlags_NoHide);
        setupColumn("Self %", 132, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Self", 80, time);
        setupColumn("Total %", 132, kNumeric);
        setupColumn("Total", 80, time);
        setupColumn("Self samples", 100, kNumeric | ImGuiTableColumnFlags_DefaultHide);
        setupColumn("Total samples", 100, kNumeric | ImGuiTableColumnFlags_DefaultHide);
        tableHeaders({
            { SelfShare, kSelfShareHelp },
            { Self, "Time in the code of the module itself, without what it calls in others." },
            { TotalShare, kTotalShareHelp },
            { Total, kTotalHelp },
            { SelfSamples, kSelfSamplesHelp },
            { TotalSamples, kTotalSamplesHelp } });

        const auto& rows = moduleList_.order.sort(shown.size(), moduleList_.version(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const ModuleCost &x = modules.costs[shown[a]], &y = modules.costs[shown[b]];
            switch (column)
            {
            case Name: return moduleLabel(x) <=> moduleLabel(y);
            case Total: case TotalShare: case TotalSamples: return byTotal(x, y);
            default: return bySelf(x, y);
            }
        });
        if (std::exchange(moduleList_.copy, false))
            copyTable(context, { "Module" }, moduleList_, rows, modules.costs, modules.samples, [](const ModuleCost& cost) { return std::vector<std::string>{ moduleLabel(cost) }; });

        std::optional<std::string> open;
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t index = shown[rows[(size_t)i]];
                const ModuleCost& cost = modules.costs[index];
                const bool chosen = module_ == cost.name;
                ImGui::TableNextRow();
                if (!chosen) heatRow((double)cost.self / (double)modules.samples);
                ImGui::TableNextColumn();
                const float top = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().CellPadding.y;
                if (selectableRow(index, chosen) && !endsDoubleClick()) module_ = chosen ? std::nullopt : std::optional(cost.name);
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) open = cost.name;
                // Checks the area and not only the item, because the link on the row takes the hover.
                const float bottom = top + ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2, left = ImGui::GetWindowPos().x;
                const bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({ left, top }, { left + ImGui::GetWindowWidth(), bottom }, false);
                moduleMenu(cost, open);
                kindSwatch(cost.kind);
                drawModuleName(cost, chosen || over, open);
                drawFigures(trace, cost, modules.samples);
            }
        endTable();
        if (!open) return;
        module_ = open;
        showFunctions(filterForModule(*open));
        context.animate();
    }

    static void moduleMenu(const ModuleCost& cost, std::optional<std::string>& open)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
        ImGui::PushID((int)ImGui::GetItemID());
        if (ImGui::BeginPopupContextItem("row"))
        {
            if (ImGui::MenuItem("Show its functions", "Double click")) open = cost.name;
            if (ImGui::MenuItem("Copy module name", nullptr, false, !cost.name.empty())) ImGui::SetClipboardText(cost.name.c_str());
            ImGui::EndPopup();
        }
        ImGui::PopID();
        ImGui::PopStyleVar();
    }

    // The name of the module with its kind and, on the row under the mouse, a link to its functions.
    static void drawModuleName(const ModuleCost& cost, bool withLink, std::optional<std::string>& open)
    {
        constexpr const char* kLink = "Show its functions";
        const float space = ImGui::GetContentRegionAvail().x, right = ImGui::GetCursorPosX() + space, wide = ImGui::CalcTextSize(kLink).x;
        const std::string label = moduleLabel(cost);
        const bool fits = ImGui::CalcTextSize(label.c_str()).x + px(24) + wide <= space;
        if (cost.name.empty()) cellText(label);
        else drawFunctionName(label, withLink && !(fits && space > px(420)) ? std::string_view() : kindLabel(cost.kind));
        if (!withLink || !fits) return;
        // In the color of the text, because the color of links is not readable on a selected row.
        ImGui::SameLine(right - wide - px(8));
        const ImVec2 at = ImGui::GetCursorScreenPos(), end{ at.x + wide, at.y + ImGui::GetTextLineHeight() };
        ImGui::PushID(cost.name.c_str());
        if (actionArea("functions", { wide, end.y - at.y })) open = cost.name;
        ImGui::PopID();
        ImDrawList* list = ImGui::GetWindowDrawList();
        list->AddText(at, palette().text, kLink);
        if (!ImGui::IsItemHovered()) return;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_HeaderHovered));     // over the link, the mouse is still on the row
        list->AddRectFilled({ at.x, end.y - px(1) }, end, palette().text);
    }

    // A function selected in another view may be far down the table. It is scrolled into view once, and
    // after that the user is free to scroll.
    int rowToReveal(ViewContext& context, const Costs& costs, const std::vector<uint32_t>& rows)
    {
        const std::optional<std::string>& wanted = context.selection().function;
        if (wanted == revealed_) return -1;
        if (!wanted) { revealed_.reset(); return -1; }
        auto found = std::ranges::find_if(rows, [&](uint32_t row) { return costs.functions[functions_.shown[row]].name == *wanted; });
        if (!costs_.stale()) revealed_ = wanted;
        if (found == rows.end()) return -1;
        context.animate();
        return (int)(found - rows.begin());
    }

    void drawNeighbors(ViewContext& context)
    {
        const Trace& trace = context.trace();
        const std::string& function = *context.selection().function;
        const TreeData* data = trees_.get(context, TreeTime::Cpu, CallOrder::Callees);
        const auto& query = trees_.query(TreeTime::Cpu, CallOrder::Callees);
        // The name is cut to leave space for the button after it.
        const float button = ImGui::CalcTextSize("Show code").x, right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        const std::string name(shortName(function));
        const float room = std::max(px(40), ImGui::GetContentRegionAvail().x - button - px(16));
        ImGui::PushFont(fonts().strong, 0);
        clippedText(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), room, palette().text, name);
        ImGui::PopFont();
        ImGui::Dummy({ room, ImGui::GetTextLineHeight() });
        tooltip(name);
        ImGui::SameLine(right - button);
        if (link("Show code")) showCode(context, function);
        tooltip("Its source lines and instructions, with the time each one takes.");
        if (!data)
        {
            if (query.error().empty()) mutedText("Calculating…");
            else mutedText(query.error());
            return;
        }
        if (neighborsFor_ != std::pair(query.generation(), function))
        {
            neighborsFor_ = { query.generation(), function };
            selected_ = data->findFunction(function);
            neighbors_ = selected_ == kNoIndex ? Neighbors{} : neighborsOf(data->tree, selected_);
        }
        if (selected_ == kNoIndex)
        {
            ImGui::PushTextWrapPos(0);
            mutedText("This function has no samples in the current selection.");
            ImGui::PopTextWrapPos();
            return;
        }
        const FunctionWeight weight = data->functions[selected_];
        const double all = (double)data->tree.total();
        ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
        cellText(std::format("Self {} ({}) · Total {} ({})", formatWeight(trace, TreeTime::Cpu, weight.self), formatPercent((double)weight.self, all),
            formatWeight(trace, TreeTime::Cpu, weight.total), formatPercent((double)weight.total, all)));
        ImGui::PopStyleColor();
        ImGui::Dummy({ 0, px(2) });

        // A single table for callers and callees, because two would not fit in a short panel.
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_SizingFixedFit;
        if (!ImGui::BeginTable("neighbors", 3, kFlags)) return;
        setupColumn("Function", 0);
        setupColumn("Share", 126, kNumeric);
        setupColumn("Time", 72, ImGui::GetContentRegionAvail().x < px(400) ? ImGuiTableColumnFlags_Disabled : 0);
        drawList(context, *data, "Called by", "Share of the function's total time that came from each caller.", neighbors_.callers, weight.total, true);
        drawList(context, *data, "Calls", "Where its total time went: its own code and each function it called.", neighbors_.callees, weight.total, false);
        ImGui::EndTable();
    }

    static void drawList(ViewContext& context, const TreeData& data, const char* title, const char* help, const std::vector<Neighbor>& list, int64_t whole, bool callers)
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, palette().field);
        heading(title);
        tooltip(help);
        ImGui::PushID(title);
        ImGuiListClipper clipper;
        clipper.Begin((int)list.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const Neighbor& n = list[(size_t)i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (n.function == kNoIndex) mutedText(callers ? "Nobody: the stack starts here" : "Its own code");
                else
                {
                    const std::string& name = data.tree.functionName(n.function);
                    if (selectableRow(n.function, false) && !endsDoubleClick()) context.select([name](Selection& s) { s.function = name; });
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) showCode(context, name);
                    kindSwatch(data.kinds[n.function]);
                    cellText(data.labels[n.function]);
                }
                ImGui::TableNextColumn();
                cellBar((double)n.weight / (double)whole, palette().heat, formatPercent((double)n.weight, (double)whole));
                ImGui::TableNextColumn();
                cellNumber(formatWeight(context.trace(), TreeTime::Cpu, n.weight));
            }
        ImGui::PopID();
    }

    ScopeHeader header_;
    Query<Scope, Costs> costs_;
    TreeQueries trees_;                         // only calculated when a function is selected

    By by_ = By::Function;
    Query<Scope, Modules> modules_;             // only calculated when the modules are on screen
    CopyButton copy_;
    Listing functions_, moduleList_;
    std::optional<std::string> module_;         // the selected row of the modules
    std::optional<std::string> revealed_;       // last selected function that was scrolled into view

    std::pair<uint64_t, std::string> neighborsFor_;
    uint32_t selected_ = kNoIndex;
    Neighbors neighbors_;
};

const RegisterView registration{ { "functions", "Functions", DockArea::Bottom, 10, "Which functions take the CPU" }, makeView<FunctionsView> };
}
}

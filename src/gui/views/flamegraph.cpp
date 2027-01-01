#include "analysis/stack_export.h"
#include "base/text.h"
#include "gui/views/calltree_data.h"
#include "gui/views/flame_canvas.h"
#include "gui/views/flame_compare.h"

#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
class FlameGraphView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        comparison_.update(context);
        if (comparison_.ready()) return comparison_.draw(context, search_);

        const TreeData* data = trees_.get(context, time_, CallOrder::Callees);
        const auto& query = trees_.query(time_, CallOrder::Callees);
        if (data) canvas().update(content(*data), search_);

        const TreeTime time = time_;
        header_.draw(context, describeTree(context.trace(), context.selection(), time_, data), notices(context, data), query.stale(), [&] { drawControls(context, data); });
        if (time != time_) { context.animate(); return; }
        comparison_.drawProgress(context);
        if (!drawTreeState(context, time_, data, query)) return;
        drawPath(context, *data);
        canvas().draw(context, content(*data), look(context, *data));
    }

    void poll() override { comparison_.poll(); }
    bool settled() const override { return comparison_.settled(); }

private:
    FlameCanvas& canvas() { return canvases_[(size_t)time_]; }

    FlameContent content(const TreeData& data) const
    {
        const auto& query = trees_.query(time_, CallOrder::Callees);
        return { query.generation(), data.tree.nodes(), data.path, data.tree.functionNames(), data.labels, data.kinds, query.stale() };
    }

    FlameLook look(ViewContext& context, const TreeData& data)
    {
        auto block = [&data](uint32_t node, FlameMatch match) {
            const float strength = match == FlameMatch::NoSearch ? 0.52f : match == FlameMatch::Match ? 0.95f : 0.16f;
            return FlameLook::Block{ kindColor(data.kinds[data.tree.nodes()[node].function]), strength, match == FlameMatch::Other ? palette().muted : 0, {} };
        };
        return { block, [this, &context, &data](const FlameCell& cell) { describeCell(context, data, cell); }, {} };
    }

    void drawControls(ViewContext& context, const TreeData* data)
    {
        if (!search_.empty() && data)
        {
            ImGui::AlignTextToFramePadding();
            const size_t found = canvas().matchedFunctions();
            mutedText(found ? std::format("{} {} · {}", formatCount(found), found == 1 ? "function" : "functions", formatPercent((double)canvas().matched(), (double)data->tree.nodes()[canvas().zoom()].total)) : canvas().zoom() ? "No matches in this block" : "No matches");
            tooltip("Share of the time on screen that goes through a match: in it or in what it called.");
            ImGui::SameLine(0, px(12));
        }
        searchBox("##search", "Highlight functions or modules", search_, px(250));
        ImGui::SameLine(0, px(12));
        time_ = timeSelector(time_);
        ImGui::SameLine(0, px(4));
        comparison_.drawChooser(context);
        ImGui::SameLine(0, 0);
        ImGui::BeginDisabled(!data || !data->tree.total());
        if (flatButton("Export…")) ImGui::OpenPopup("export");
        ImGui::EndDisabled();
        tooltip("Saves these stacks for other flame graph tools. The file holds names of functions and modules, and nothing else.");
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
        if (ImGui::BeginPopup("export"))
        {
            if (ImGui::MenuItem("Speedscope (.json)…")) saveStacks(context, false);
            if (ImGui::MenuItem("Folded stacks (.folded)…")) saveStacks(context, true);
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    std::vector<Notice> notices(ViewContext& context, const TreeData* data) const
    {
        std::vector<Notice> out = treeNotices(context, time_, data);
        if (exported_) out.push_back(*exported_);
        return out;
    }

    // Exports the whole tree of the scope, because the zoom and the search only change how it is shown.
    void saveStacks(ViewContext& context, bool folded)
    {
        // The text is made now: the dialog opens after the frame, and by then the tree may have changed.
        const TreeData* data = trees_.get(context, time_, CallOrder::Callees);
        if (!data) return;
        const StackUnits units = stackUnits(context.trace(), time_ == TreeTime::Waiting, folded);
        const std::string title = describeScope(context.trace(), data->scope) + (time_ == TreeTime::Waiting ? ", waiting time" : ", CPU time");
        std::string contents = folded ? foldedStacks(data->tree, units) : speedscopeStacks(data->tree, units, title);
        exportText(context, folded ? FileType{ L"Folded stacks (*.folded)", L"*.folded" } : FileType{ L"Speedscope (*.json)", L"*.json" }, folded ? L"stacks.folded" : L"stacks.json", std::move(contents), exported_);
    }

    // The path to the zoomed call, and what the colors mean.
    void drawPath(ViewContext& context, const TreeData& data)
    {
        const float available = ImGui::GetContentRegionAvail().x, left = ImGui::GetCursorPosX(), legend = legendWidth_;
        const bool together = available - legend >= px(300);
        const float room = together ? available - legend - px(16) : available;

        if (!canvas().zoom()) mutedText("All code. Double-click a block to zoom in.");
        else canvas().drawBreadcrumb(context, content(data), room);

        if (together) ImGui::SameLine(left + available - legend);
        ImGui::BeginGroup();
        bool first = true;
        int64_t whole = 0;
        for (int64_t own : canvas().ownByKind()) whole += own;
        for (size_t kind = 0; kind < kCodeKinds; ++kind)
        {
            const int64_t own = canvas().ownByKind()[kind];
            if (!own && kind == (size_t)CodeKind::Unknown) continue;
            if (!first) ImGui::SameLine(0, px(16));
            first = false;
            ImGui::BeginGroup();
            legendItem(kindColor((CodeKind)kind), kindLabel((CodeKind)kind));
            // Only for CPU time. Every wait ends inside the kernel, so its share would always be 100%.
            if (time_ == TreeTime::Cpu)
            {
                ImGui::SameLine(0, px(5));
                const double share = whole ? 100.0 * (double)own / (double)whole : 0;
                text(own && share < 0.5 ? "<1%" : std::format("{:.0f}%", share));
            }
            ImGui::EndGroup();
            tooltip(kindHelp((CodeKind)kind, time_ == TreeTime::Cpu));
        }
        ImGui::EndGroup();
        if (float width = ImGui::GetItemRectSize().x; std::abs(width - legendWidth_) > 0.5f)
        {
            legendWidth_ = width;
            context.animate();
        }
    }

    static std::string kindHelp(CodeKind kind, bool shares)
    {
        std::string help;
        switch (kind)
        {
        case CodeKind::Program: help = "Code outside Windows and drivers: the game, its engine and its libraries."; break;
        case CodeKind::Windows: help = "Windows libraries that run inside the process."; break;
        case CodeKind::Driver: help = "Drivers, including the part of the graphics driver that runs inside the game."; break;
        case CodeKind::Kernel: help = "The Windows kernel and its window manager (win32k)."; break;
        default: help = "Code outside any known module, usually generated while running (JIT)."; break;
        }
        return shares ? help + "\nThe share is the time spent in its own code, of what is on screen." : help;
    }

    void describeCell(ViewContext& context, const TreeData& data, const FlameCell& cell)
    {
        const Trace& trace = context.trace();
        const CallTreeNode& node = data.tree.nodes()[cell.node];
        const double all = (double)data.tree.total();
        auto line = [&](const char* label, int64_t weight) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cellNumber(formatPercent((double)weight, all));
            ImGui::TableNextColumn();
            cellNumber(formatWeight(trace, time_, weight));
            ImGui::TableNextColumn();
            mutedText(label);
        };
        auto figures = [&](auto body) {
            if (!ImGui::BeginTable("figures", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) return;
            body();
            ImGui::EndTable();
        };
        if (cell.folded)
        {
            heading(cell.folded == 1 ? "1 call too narrow to draw" : std::format("{} calls too narrow to draw", formatCount(cell.folded)));
            figures([&] { line("together", cell.weight); });
            mutedText("Zoom into the block above to see them.");
            return;
        }
        const std::string& function = data.tree.functionName(node.function);
        const FunctionName name = splitName(function);
        ImGui::PushTextWrapPos(px(560));
        heading(name.name);
        ImGui::PopTextWrapPos();
        kindSwatch(data.kinds[node.function]);
        mutedText(name.module.empty() ? std::string(kindLabel(data.kinds[node.function])) : std::string(name.module) + " · " + kindLabel(data.kinds[node.function]) + (data.tree.functionInlined(node.function) ? " · inlined into its caller" : ""));
        figures([&] {
            line("in this call and what it called", node.total);
            if (node.self || time_ == TreeTime::Cpu) line("in its own code", node.self);
            if (const int64_t everywhere = data.functions[node.function].total; everywhere > node.total) line("adding up every place it is called from", everywhere);
        });
        if (canvas().zoom() && canvas().zoom() != cell.node)
            mutedText(formatPercent((double)node.total, (double)data.tree.nodes()[canvas().zoom()].total) + " of the zoomed block");
    }

    ScopeHeader header_;
    TreeQueries trees_;
    TreeTime time_ = TreeTime::Cpu;
    std::array<FlameCanvas, 2> canvases_;       // by kind of time
    FlameComparison comparison_;
    std::string search_;
    float legendWidth_ = 0;
    std::optional<Notice> exported_;            // the result of the last export
};

const RegisterView registration{ { "flamegraph", "Flame graph", DockArea::Bottom, 30, "The call tree as a picture: the wider, the more time" }, makeView<FlameGraphView> };
}
}

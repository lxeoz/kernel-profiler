#include "gui/views/calltree_data.h"
#include "gui/views/code_link.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_set>

// The Call tree view: from the entry point of the threads down, or from each function up to its callers.
namespace kprof::gui
{
namespace
{
constexpr size_t kExpandLimit = 20'000;         // nodes opened by "expand everything below"

class CallTreeView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        const TreeData* data = trees_.get(context, time_, order_);
        const auto& query = trees_.query(time_, order_);
        TreeState& state = states_[TreeQueries::index(time_, order_)];
        if (data) update(context, *data, query, state);

        const TreeTime time = time_;
        const CallOrder order = order_;
        header_.draw(context, describeTree(trace, context.selection(), time_, data), treeNotices(context, time_, data), query.stale(), [&] { drawControls(data, state); });
        if (time != time_ || order != order_) { context.animate(); return; }
        if (!drawTreeState(context, time_, data, query)) return;
        drawTree(context, *data, state);
    }

private:
    // What the user did in each of the four trees. It refers to nodes by their path, which stays the same
    // after a new calculation.
    struct TreeState
    {
        std::unordered_set<uint64_t> expanded;
        bool automatic = true;                  // until the user opens or closes something
        uint64_t openedFor = 0;                 // Query generation for which it was opened automatically
        uint64_t cursor = 0;                    // last row used
        uint64_t reveal = 0;                    // node to scroll to in the next frame
        bool focus = false;                     // also give it the keyboard focus

        uint64_t rowsFor = 0;                   // Query generation that the fields below are for; 0 = they must be made again
        std::vector<uint32_t> rows;             // all the rows, in order, including the ones out of view

        std::pair<uint64_t, std::optional<std::string>> occurrencesFor;
        std::vector<uint32_t> occurrences;      // nodes of the selected function, heaviest first
        size_t occurrence = 0;
        std::optional<std::string> followed;    // selected function that has already been scrolled into view
    };

    void update(ViewContext& context, const TreeData& data, const Query<TreeKey, TreeData>& query, TreeState& state)
    {
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        if (state.automatic && state.openedFor != query.generation() && nodes.size() > 1)
        {
            // Top-down, the interesting part is many levels below, so the hottest path is opened. Bottom-up, it
            // is already the first level.
            state.openedFor = query.generation();
            state.expanded.clear();
            if (order_ == CallOrder::Callees) expandHottest(data, state, 0);
            else if (time_ == TreeTime::Waiting) expandKernel(data, state);
        }

        const std::optional<std::string>& function = context.selection().function;
        if (state.occurrencesFor != std::pair(query.generation(), function))
        {
            state.occurrencesFor = { query.generation(), function };
            state.occurrences.clear();
            state.occurrence = 0;
            if (const uint32_t id = function ? data.findFunction(*function) : kNoIndex; id != kNoIndex)
            {
                for (uint32_t i = 1; i < nodes.size(); ++i)
                    if (nodes[i].function == id) state.occurrences.push_back(i);
                std::ranges::stable_sort(state.occurrences, std::ranges::greater{}, [&](uint32_t i) { return nodes[i].total; });
                auto current = std::ranges::find(state.occurrences, state.cursor, [&](uint32_t i) { return data.path[i]; });
                if (current != state.occurrences.end()) state.occurrence = (size_t)(current - state.occurrences.begin());
            }
        }
        // Goes to a function selected in another view. Only once, and not after every calculation, or the
        // tree would jump while a time range is dragged.
        if (state.followed != function && !query.stale())
        {
            state.followed = function;
            if (!state.occurrences.empty()) show(data, state, state.occurrences[state.occurrence]);
        }
        if (state.rowsFor != query.generation())
        {
            state.rowsFor = query.generation();
            layout(data, state);
        }
    }

    static bool hasChildren(const CallTreeNode& node) { return node.firstChild != kNoIndex; }

    // Only walks what is expanded: a closed branch is skipped in one step.
    static void layout(const TreeData& data, TreeState& state)
    {
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        state.rows.clear();
        for (uint32_t i = 1; i < nodes.size();)
        {
            state.rows.push_back(i);
            i = hasChildren(nodes[i]) && state.expanded.contains(data.path[i]) ? nodes[i].firstChild : nodes[i].subtreeEnd;
        }
    }

    static void toggle(const TreeData& data, TreeState& state, uint32_t node)
    {
        state.automatic = false;
        if (!state.expanded.erase(data.path[node])) state.expanded.insert(data.path[node]);
        state.rowsFor = 0;
    }

    static void show(const TreeData& data, TreeState& state, uint32_t node)
    {
        state.automatic = false;
        state.cursor = state.reveal = data.path[node];
        for (uint32_t i = data.tree.nodes()[node].parent; i != 0 && i != kNoIndex; i = data.tree.nodes()[i].parent) state.expanded.insert(data.path[i]);
        state.rowsFor = 0;
    }

    // Follows the heaviest call down until a function takes more time itself than any of its calls.
    uint32_t expandHottest(const TreeData& data, TreeState& state, uint32_t from) const
    {
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        auto kernel = [&](uint32_t node) { return node && data.kinds[nodes[node].function] == CodeKind::Kernel; };
        uint32_t node = from;
        while (hasChildren(nodes[node]) && (node == 0 || nodes[node].self < nodes[nodes[node].firstChild].total))
        {
            // Every wait goes through the same dozen kernel functions. What matters is the call that
            // started it.
            if (time_ == TreeTime::Waiting && order_ == CallOrder::Callees && node && !kernel(node) && kernel(nodes[node].firstChild)) break;
            if (node) state.expanded.insert(data.path[node]);
            node = nodes[node].firstChild;
        }
        state.rowsFor = 0;
        return node;
    }

    // Bottom-up, every wait starts with those same kernel functions, so they are opened up to the first caller outside the kernel.
    static void expandKernel(const TreeData& data, TreeState& state)
    {
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        for (uint32_t i = nodes[0].firstChild; i != kNoIndex && data.kinds[nodes[i].function] == CodeKind::Kernel; i = nodes[i].firstChild)
        {
            state.expanded.insert(data.path[i]);
            if (nodes[i].firstChild != kNoIndex) state.reveal = data.path[nodes[i].firstChild];
        }
        state.rowsFor = 0;
    }

    static void expandBelow(const TreeData& data, TreeState& state, uint32_t from)
    {
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        state.automatic = false;
        const uint32_t end = std::min<uint32_t>(nodes[from].subtreeEnd, from + (uint32_t)kExpandLimit);
        for (uint32_t i = from; i < end; ++i)
            if (hasChildren(nodes[i])) state.expanded.insert(data.path[i]);
        state.rowsFor = 0;
    }

    static void collapseBelow(const TreeData& data, TreeState& state, uint32_t from)
    {
        state.automatic = false;
        for (uint32_t i = from; i < data.tree.nodes()[from].subtreeEnd; ++i) state.expanded.erase(data.path[i]);
        state.rowsFor = 0;
    }

    void drawControls(const TreeData* data, TreeState& state)
    {
        const bool usable = data && data->tree.nodes().size() > 1;
        if (usable && !state.occurrences.empty()) drawOccurrences(*data, state);
        ImGui::BeginDisabled(!usable);
        if (flatButton("Hottest path") && usable) show(*data, state, expandHottest(*data, state, 0));
        tooltip("Opens the heaviest call at each level, down to where the time is actually spent.\nWith H it starts from the current row.");
        ImGui::SameLine(0, 0);
        if (flatButton("Collapse all"))
        {
            state.automatic = false;
            state.expanded.clear();
            state.rowsFor = 0;
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, px(12));
        order_ = (CallOrder)segmented("order", (int)order_, {
            { "Top-down", "From each thread's first function to what it ended up calling." },
            { "Bottom-up", "From the functions where the time was spent to who called them." } });
        ImGui::SameLine(0, px(12));
        time_ = timeSelector(time_);
    }

    // Moves among the places where the selected function is called from.
    void drawOccurrences(const TreeData& data, TreeState& state)
    {
        const size_t count = state.occurrences.size();
        auto go = [&](size_t to) { state.occurrence = to; show(data, state, state.occurrences[to]); };
        ImGui::BeginDisabled(count < 2);
        if (iconButton("##previous", Icon::Previous, "Previous place where the selected function appears")) go((state.occurrence + count - 1) % count);
        ImGui::SameLine(0, 0);
        ImGui::AlignTextToFramePadding();
        mutedText(std::format("{} of {}", formatCount(state.occurrence + 1), formatCount(count)));
        tooltip("Places in this tree where the selected function appears, heaviest first.");
        ImGui::SameLine(0, 0);
        if (iconButton("##next", Icon::Next, "Next place where the selected function appears")) go((state.occurrence + 1) % count);
        ImGui::EndDisabled();
        toolbarGap();
    }

    void drawTree(ViewContext& context, const TreeData& data, TreeState& state)
    {
        if (!state.rowsFor)
        {
            // Something may have been opened or closed in this same frame.
            state.rowsFor = trees_.query(time_, order_).generation();
            layout(data, state);
        }
        // The figures go first, so that deep calls have all the remaining width. Bottom-up there is a single
        // figure: the self time of the function and, below it, the part that comes from each caller.
        const bool down = order_ == CallOrder::Callees;
        if (!beginTable(down ? "down" : "up", down ? 5 : 3, 760)) return;
        const ImGuiTableColumnFlags figure = ImGuiTableColumnFlags_NoSort | kNumeric;
        setupColumn(down ? "Total %" : "Self %", 140, figure);
        setupColumn(down ? "Total" : "Self", 85, figure);
        if (down) setupColumn("Self %", 70, figure);
        if (down) setupColumn("Self", 85, figure);
        setupColumn(down ? "Function" : "Function, and who called it", 0, ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_NoHide);
        // The headers do nothing, so the keyboard skips them and Home goes to the first row.
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        constexpr const char* kCallerHelp = "In the first rows, time in the function itself. Under them, the part of it that came from each caller.";
        if (down) tableHeaders({ { 0, kTotalShareHelp }, { 1, kTotalHelp }, { 2, kSelfShareHelp }, { 3, kSelfHelp } });
        else tableHeaders({ { 0, kCallerHelp }, { 1, kCallerHelp } });
        ImGui::PopItemFlag();

        const Trace& trace = context.trace();
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        const double all = (double)data.tree.total();
        const float shift = indentShift(data, state);
        int reveal = -1;
        if (state.reveal)
        {
            auto found = std::ranges::find(state.rows, state.reveal, [&](uint32_t node) { return data.path[node]; });
            if (found != state.rows.end()) reveal = (int)(found - state.rows.begin());
        }
        arrow_ = std::exchange(nextArrow_, kNoIndex);
        firstRow_ = INT_MAX;
        lastRow_ = 0;
        Action action;
        ImGuiListClipper clipper;
        clipper.Begin((int)state.rows.size());
        if (reveal >= 0) clipper.IncludeItemByIndex(reveal);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t index = state.rows[(size_t)i];
                const CallTreeNode& node = nodes[index];
                const std::string& function = data.tree.functionName(node.function);
                const bool selected = context.selection().function == function;
                ImGui::TableNextRow();
                // The selected row has its own color, and the heat would spoil it.
                if (time_ == TreeTime::Cpu && !selected) heatRow((double)(down ? node.self : node.total) / all);
                ImGui::TableNextColumn();
                // The id of the row comes from its path, so the keyboard focus stays on it when the tree changes.
                const bool pressed = selectableRow((uint32_t)(data.path[index] ^ data.path[index] >> 32), selected);
                if (ImGui::IsItemVisible()) { firstRow_ = std::min(firstRow_, i); lastRow_ = std::max(lastRow_, i); }
                handleRow(context, data, state, index, pressed, action);
                if (i == reveal)
                {
                    ImGui::SetScrollHereY(0.4f);
                    if (state.focus) ImGui::FocusItem();
                    context.animate();
                }
                cellBar((double)node.total / all, time_ == TreeTime::Cpu ? palette().heat : palette().waiting, formatPercent((double)node.total, all));
                ImGui::TableNextColumn();
                cellNumber(formatWeight(trace, time_, node.total));
                if (down)
                {
                    ImGui::TableNextColumn();
                    if (node.self) cellNumber(formatPercent((double)node.self, all));
                    ImGui::TableNextColumn();
                    if (node.self) cellNumber(formatWeight(trace, time_, node.self));
                }
                ImGui::TableNextColumn();
                drawName(data, state, index, shift);
            }
        state.reveal = 0;
        state.focus = false;
        endTable();
        apply(context, data, state, action);
    }

    // What the user asked for while the rows were drawn. It is done afterwards, because it changes the rows.
    struct Action
    {
        enum Kind { None, Select, Toggle, Parent, FirstChild, Hottest, ExpandAll, CollapseAll } kind = None;
        uint32_t node = 0;
    };

    void handleRow(ViewContext& context, const TreeData& data, TreeState& state, uint32_t index, bool pressed, Action& action)
    {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        const CallTreeNode& node = data.tree.nodes()[index];
        const ImGuiID id = ImGui::GetItemID();
        const bool open = state.expanded.contains(data.path[index]);
        const bool byKeyboard = g.NavActivateId == id;
        if (pressed)
        {
            const bool onArrow = !byKeyboard && index == arrow_;
            action = { onArrow ? Action::Toggle : Action::Select, index };
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && index != arrow_ && hasChildren(node)) action = { Action::Toggle, index };
        drawRowMenu(context, data, index, action);

        if (g.NavId != id || g.NavWindow != ImGui::GetCurrentWindow()) return;
        // As in any tree: right opens a node or goes to its first child, left closes it or goes to its parent.
        if (g.NavMoveDir == ImGuiDir_Right && hasChildren(node)) action = { open ? Action::FirstChild : Action::Toggle, index };
        else if (g.NavMoveDir == ImGuiDir_Left && open && hasChildren(node)) action = { Action::Toggle, index };
        else if (g.NavMoveDir == ImGuiDir_Left && node.parent) action = { Action::Parent, index };
        if (g.NavMoveDir == ImGuiDir_Left || g.NavMoveDir == ImGuiDir_Right) ImGui::NavMoveRequestCancel();
        if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_H, false)) action = { Action::Hottest, index };
        if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_KeypadMultiply, false)) action = { Action::ExpandAll, index };
    }

    void drawRowMenu(ViewContext& context, const TreeData& data, uint32_t index, Action& action)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
        ImGui::PushID(ImGui::GetItemID());
        if (ImGui::BeginPopupContextItem("row"))
        {
            const bool children = hasChildren(data.tree.nodes()[index]);
            showCodeItem(context, data.tree.functionName(data.tree.nodes()[index].function));
            ImGui::Separator();
            if (ImGui::MenuItem("Hottest path from here", "H", false, children)) action = { Action::Hottest, index };
            if (ImGui::MenuItem("Expand everything below", "Num *", false, children)) action = { Action::ExpandAll, index };
            if (ImGui::MenuItem("Collapse everything below", nullptr, false, children)) action = { Action::CollapseAll, index };
            ImGui::Separator();
            if (ImGui::MenuItem("Copy function name")) ImGui::SetClipboardText(data.tree.functionName(data.tree.nodes()[index].function).c_str());
            if (ImGui::MenuItem("Copy call path"))
            {
                std::string path;
                for (uint32_t i = index; i != 0; i = data.tree.nodes()[i].parent) path = data.tree.functionName(data.tree.nodes()[i].function) + "\n" + path;
                ImGui::SetClipboardText(path.c_str());
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
        ImGui::PopStyleVar();
    }

    void apply(ViewContext& context, const TreeData& data, TreeState& state, const Action& action)
    {
        if (action.kind == Action::None) return;
        const CallTreeNode& node = data.tree.nodes()[action.node];
        state.cursor = data.path[action.node];
        switch (action.kind)
        {
        case Action::Select:
            state.followed = data.tree.functionName(node.function);     // it is already in view
            context.select([function = *state.followed](Selection& s) { s.function = function; });
            state.occurrencesFor = {};
            break;
        case Action::Toggle: toggle(data, state, action.node); break;
        case Action::Parent: show(data, state, node.parent); state.focus = true; break;
        case Action::FirstChild: show(data, state, node.firstChild); state.focus = true; break;
        case Action::Hottest: show(data, state, expandHottest(data, state, action.node)); state.focus = true; break;
        case Action::ExpandAll: expandBelow(data, state, action.node); break;
        case Action::CollapseAll: collapseBelow(data, state, action.node); break;
        case Action::None: break;
        }
        context.animate();
    }

    static float indentStep() { return px(12); }

    // With very deep calls the indentation would push the names out of view. When every visible row is
    // deep, the indentation that they all share is removed.
    float indentShift(const TreeData& data, const TreeState& state) const
    {
        const std::vector<CallTreeNode>& nodes = data.tree.nodes();
        uint32_t least = UINT32_MAX, most = 0;
        for (int i = firstRow_; i <= lastRow_ && i < (int)state.rows.size(); ++i)
        {
            const uint32_t depth = nodes[state.rows[(size_t)i]].depth - 1;
            least = std::min(least, depth);
            most = std::max(most, depth);
        }
        if (least == UINT32_MAX) return 0;
        const float room = ImGui::GetWindowWidth() * 0.32f, needed = (float)most * indentStep();
        return needed <= room ? 0 : std::min(std::ceil((needed - room) / indentStep()), (float)least) * indentStep();
    }

    void drawName(const TreeData& data, TreeState& state, uint32_t index, float shift)
    {
        const CallTreeNode& node = data.tree.nodes()[index];
        ImDrawList* list = ImGui::GetWindowDrawList();
        const float indent = (float)(node.depth - 1) * indentStep() - shift, line = ImGui::GetTextLineHeight(), arrow = px(16);
        const ImVec2 cell = ImGui::GetCursorScreenPos();
        const float padding = ImGui::GetStyle().CellPadding.y;
        for (float x = indentStep() / 2; x < indent; x += indentStep())
            list->AddLine({ std::floor(cell.x + x) + 0.5f, cell.y - padding }, { std::floor(cell.x + x) + 0.5f, cell.y + line + padding }, palette().grid);

        const ImVec2 at{ cell.x + indent, cell.y };
        if (hasChildren(node))
        {
            const bool hovered = ImGui::IsMouseHoveringRect({ at.x - px(3), at.y - padding }, { at.x + arrow, at.y + line + padding });
            if (hovered) nextArrow_ = index;
            const bool open = state.expanded.contains(data.path[index]);
            drawArrow(list, { at.x + px(5), at.y + line / 2 }, open, hovered ? palette().text : palette().muted);
        }
        ImGui::SetCursorScreenPos({ at.x + arrow, at.y });
        kindSwatch(data.kinds[node.function]);
        const std::string_view module = splitName(data.tree.functionName(node.function)).module;
        if (data.tree.functionInlined(node.function)) drawFunctionName(data.labels[node.function], "inlined · " + std::string(module));
        else drawFunctionName(data.labels[node.function], module);
    }

    ScopeHeader header_;
    TreeQueries trees_;
    TreeTime time_ = TreeTime::Cpu;
    CallOrder order_ = CallOrder::Callees;
    std::array<TreeState, 4> states_;
    int firstRow_ = INT_MAX, lastRow_ = 0;      // visible in the last frame
    // The row whose arrow is under the mouse, in the last frame and in the one being drawn.
    uint32_t arrow_ = kNoIndex, nextArrow_ = kNoIndex;
};

const RegisterView registration{ { "calltree", "Call tree", DockArea::Bottom, 20, "Who calls each function, and what each one asks for" }, makeView<CallTreeView> };
}
}

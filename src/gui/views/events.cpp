#include "analysis/program_choice.h"
#include "analysis/program_events.h"
#include "base/text.h"
#include "gui/theme.h"
#include "gui/view.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_scope.h"

// The Events view: the moments that the user marked and the programs that opened and closed, next to the slow frames of the game.
namespace kprof::gui
{
namespace
{
class EventsView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        const std::vector<Row>* rows = rows_.get(context.document(), 0, UsesNames::No, [](const AnalysisContext& c, std::stop_token) { return rowsOf(c.trace()); });
        header_.draw(context, describeScope(trace, { .range = context.selection().range }), {}, rows_.stale(), [&] {
            copy_.button(context);
            ImGui::SameLine(0, px(8));
            if (searchBox("##search", "Find a program", query_, px(220))) ++filterVersion_;
        });
        if (!rows)
        {
            if (rows_.error().empty()) emptyState("Calculating…", "Looking for what happened next to each slow frame.");
            else emptyState("Calculation failed", rows_.error());
        }
        else if (rows->empty()) emptyState("Nothing happened meanwhile", "No program opened or closed while recording, and no moment was marked. To mark one while playing, press the keys that Settings shows.");
        else drawRows(context, *rows);
    }

private:
    struct Row
    {
        PcEvent event;
        std::string what, near;
    };

    static std::vector<Row> rowsOf(const Trace& trace)
    {
        FrameBlame blame;
        if (!trace.graphics.frames.empty())
            if (const auto game = presentingProcess(trace, {})) blame = blameFrames(trace, nullptr, { .process = *game });
        std::vector<Row> rows;
        for (const PcEvent& event : pcEvents(trace, blame.sequences.empty() ? nullptr : &blame.sequences[0])) rows.push_back({ event, pcEventText(trace, event), nearFrameText(trace, event) });
        return rows;
    }

    enum Column { Time, What, Near, ColumnCount };

    void drawRows(ViewContext& context, const std::vector<Row>& all)
    {
        const Trace& trace = context.trace();
        if (!beginTable("table", ColumnCount, 800)) return;
        setupColumn("When", 100, ImGuiTableColumnFlags_DefaultSort);
        setupColumn("What", 0);
        setupColumn("Of the game, around then", 360);
        tableHeaders();
        const auto& sorted = order_.sort(all.size(), rows_.generation() * 1'000'003 + filterVersion_, [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const Row &x = all[a], &y = all[b];
            switch (column)
            {
            case What: return x.what <=> y.what;
            // Sorted by how long the frame took, because all the texts start with the same words.
            case Near: return std::pair(x.event.around.slow, x.event.around.t1 - x.event.around.t0) <=> std::pair(y.event.around.slow, y.event.around.t1 - y.event.around.t0);
            default: return x.event.time <=> y.event.time;
            }
        });
        const TimeRange range = context.selection().range;
        const TextMatcher matcher(query_);
        std::vector<uint32_t> rows;
        for (uint32_t row : sorted)
            if (all[row].event.time >= range.t0 && all[row].event.time <= range.t1 && (matcher.empty() || matcher.matches(all[row].what))) rows.push_back(row);
        copy_.table(context, rows, [&](uint32_t row) { return std::vector<std::string>{ formatTime(trace, all[row].event.time), all[row].what, all[row].near }; });
        if (rows.empty())
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(What);
            cellText("Nothing in this selection");
        }
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) drawRow(context, all[rows[(size_t)i]], rows[(size_t)i]);
        endTable();
    }

    static void drawRow(ViewContext& context, const Row& row, uint32_t id)
    {
        const PcEvent& event = row.event;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const bool framed = event.around.frame != kNoIndex;
        if (selectableRow(id, false) && framed)
            context.select([around = event.around](Selection& s) {
                s.frame = around.frame;
                s.range = { around.t0, around.t1 };
            });
        if (framed) tooltip("Click to go to that frame.");
        cellNumber(formatTime(context.trace(), event.time));
        ImGui::TableNextColumn();
        if (event.kind == PcEventKind::Marked) ImGui::PushStyleColor(ImGuiCol_Text, palette().warning);
        cellText(row.what);
        if (event.kind == PcEventKind::Marked) ImGui::PopStyleColor();
        ImGui::TableNextColumn();
        cellText(row.near);
        if (framed && event.kind != PcEventKind::Marked) tooltip("That they happened at the same time does not prove that one caused the other.");
    }

    ScopeHeader header_;
    Query<int, std::vector<Row>> rows_;
    RowOrder order_;
    TableCopy copy_;
    std::string query_;
    uint32_t filterVersion_ = 0;
};

const RegisterView registration{ { "events", "Events", DockArea::Bottom, 48, "The moments you marked, and the programs that opened and closed" }, makeView<EventsView> };
}
}

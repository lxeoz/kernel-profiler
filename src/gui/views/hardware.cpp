#include "analysis/culprit_names.h"
#include "analysis/process_label.h"
#include "analysis/work_change.h"
#include "gui/views/copy_button.h"
#include "gui/views/hardware_data.h"

#include <algorithm>
#include <format>

// The Hardware view: how much work the processor did and how fast, from its own counters.
namespace kprof::gui
{
namespace
{
constexpr const char* kPerCycleHelp = "Instructions per cycle: how much the processor gets done in each tick of its clock. "
    "Modern ones can go beyond 3; well under 1 usually means that it is waiting for memory.";
constexpr const char* kClockHelp = "The real speed of the clock while it was running, not the advertised one.";
constexpr const char* kInstructionsHelp = "How much work the program did. Waiting in a loop also counts as work.";
constexpr const char* kCacheHelp = "For every 1,000 instructions: how often the data was not in the cache and had to come from further away.";
constexpr const char* kBranchHelp = "For every 1,000 instructions: how often the processor guessed wrong what came next and had to start over.";

std::string figure(double value) { return std::format("{:.{}f}", value, value < 9.995 ? 2 : value < 99.95 ? 1 : 0); }
std::string times(double value, double usual) { return usual > 0 ? std::format("{:.1f}×", value / usual) : std::string(); }

class HardwareView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        if (!trace.counters.recorded())
        {
            emptyState("No hardware counters in this capture", "They tell whether a slow frame did more work or the same work slower. They are only there if they were "
                "turned on before recording: \"Hardware counters\" is among the options of the start page when this PC has them.");
            return;
        }
        const Scope scope = scopeOf(context.selection());
        const HardwareData* data = data_.get(context.document(), scope, UsesNames::Yes, [scope](const AnalysisContext& c, std::stop_token stop) { return calculateHardware(c, scope, stop); });
        header_.draw(context, describeScope(trace, data ? data->scope : scope), noticesOf(trace, data), data_.stale(), [&] {
            copy_.button(context);
            ImGui::SameLine(0, px(8));
            table_ = segmented("table", table_, { { "By program", "The processes, or the threads of the chosen one." }, { "By CPU", "Each logical CPU, while it was busy." },
                { "By code", "Which functions cause the events that were sampled." }, { "By frame", "What the thread that presents did in each frame." } });
        });
        if (!data)
        {
            if (data_.error().empty()) emptyState("Calculating…", "Adding up what the processor counted.");
            else emptyState("Calculation failed", data_.error());
            return;
        }
        drawFacts(trace, *data);
        ImGui::Dummy({ 0, px(6) });
        switch (table_)
        {
        case 0: drawOwners(context, *data); break;
        case 1: drawCpus(context, *data); break;
        case 2: drawCode(context, *data); break;
        default: drawFrames(context, *data); break;
        }
    }

private:
    // The counters without a fixed column, all shown per 1,000 instructions.
    struct Extra
    {
        size_t counter = 0;
        std::string title, help;
    };

    static std::vector<Extra> extrasOf(const Trace& trace)
    {
        const CounterRoles roles = rolesOf(trace.counters.names);
        std::vector<Extra> extras;
        for (size_t i = 0; i < trace.counters.names.size(); ++i)
        {
            if ((int)i == roles.cycles || (int)i == roles.instructions) continue;
            if ((int)i == roles.cacheMisses) extras.push_back({ i, "Cache misses", kCacheHelp });
            else if ((int)i == roles.branchMisses) extras.push_back({ i, "Branch misses", kBranchHelp });
            else extras.push_back({ i, trace.counters.names[i], "For every 1,000 instructions." });
        }
        return extras;
    }

    static std::vector<Notice> noticesOf(const Trace& trace, const HardwareData* data)
    {
        std::vector<Notice> notices;
        if (trace.counters.disturbedCpus)
            notices.push_back({ std::format("{} CPUs left out", trace.counters.disturbedCpus), "Another program changed their counters while recording, so their figures cannot be trusted." });
        if (data && data->total.ticks > 0 && !data->figures)
            notices.push_back({ "Too little was counted", "The processor does not count what a virtual machine does for whoever is outside. Without figures for most of the time, none are given." });
        return notices;
    }

    static void drawFacts(const Trace& trace, const HardwareData& data)
    {
        auto known = [&](const std::string& value) { return data.figures ? value : "–"; };
        const WorkFigures all = data.figures.value_or(WorkFigures{});
        std::vector<Fact> facts{
            { "CPU time", formatDuration(trace, (int64_t)data.total.ticks), "", "Running, all CPUs added up, without DPCs or ISRs." },
            { "Instructions", known(instructionsText(all.instructions)), "", kInstructionsHelp },
            { "Per cycle", known(figure(all.perCycle)), "", kPerCycleHelp },
            { "Clock speed", known(std::format("{:.2f}", all.ghz)), data.figures ? "GHz" : "", kClockHelp } };
        const CounterRoles roles = rolesOf(trace.counters.names);
        for (const Extra& extra : extrasOf(trace)) facts.push_back({ extra.title + " / 1,000", known(figure(perThousand(data.total, roles, extra.counter))), "", extra.help });
        factStrip("figures", facts);
    }

    // ---- Processes, threads and CPUs, all with the same figures

    enum WorkColumn { Name, Id, Running, Instructions, PerCycle, Clock, FirstExtra };

    static int setupWorkTable(const char* id, const char* name, const char* number, const std::vector<Extra>& extras)
    {
        const int columns = FirstExtra + (int)extras.size();
        const float least = (number ? 716.0f : 550.0f) + 154 * (float)extras.size();
        // A table of CPUs does not stretch, because in a wide view the figures would be far from the number of the CPU.
        const float width = number ? 0 : std::min(ImGui::GetContentRegionAvail().x, px(least + 10));
        if (!beginTable(id, columns, least, 0, { width, 0 })) return 0;
        setupColumn(name, 0);
        setupColumn(number ? number : "", 60, kNumeric | (number ? 0 : ImGuiTableColumnFlags_Disabled));
        setupColumn("CPU time", 170, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Instructions", 105, kNumeric);
        setupColumn("Per cycle", 70, kNumeric);
        setupColumn("Clock", 75, kNumeric);
        for (const Extra& extra : extras) setupColumn((extra.title + " / 1,000").c_str(), 138, kNumeric);
        std::vector<ColumnHelp> help{ { Running, "Running, without DPCs or ISRs." }, { Instructions, kInstructionsHelp }, { PerCycle, kPerCycleHelp }, { Clock, kClockHelp } };
        for (size_t i = 0; i < extras.size(); ++i) help.push_back({ FirstExtra + (int)i, extras[i].help.c_str() });
        tableHeaders(help);
        return columns;
    }

    static std::partial_ordering compareWorkRows(const Trace& trace, const std::vector<Extra>& extras, int column, const WorkRow& a, const WorkRow& b)
    {
        // Rows without figures count as the smallest.
        if (column >= Instructions && a.figures.has_value() != b.figures.has_value()) return a.figures.has_value() <=> b.figures.has_value();
        if (column < Instructions || !a.figures) return a.ticks <=> b.ticks;
        const CounterRoles roles = rolesOf(trace.counters.names);
        switch (column)
        {
        case Instructions: return a.figures->instructions <=> b.figures->instructions;
        case PerCycle:     return a.figures->perCycle <=> b.figures->perCycle;
        case Clock:        return a.figures->ghz <=> b.figures->ghz;
        default:           break;
        }
        const size_t counter = extras[std::min<size_t>((size_t)(column - FirstExtra), extras.size() - 1)].counter;
        return perThousand(a.totals, roles, counter) <=> perThousand(b.totals, roles, counter);
    }

    // The texts of a row, by WorkColumn.
    static std::vector<std::string> workCells(const Trace& trace, const std::vector<Extra>& extras, const WorkRow& row, std::string name, std::string id)
    {
        const CounterRoles roles = rolesOf(trace.counters.names);
        std::vector<std::string> cells{ std::move(name), std::move(id), formatMs(trace.ms((int64_t)row.ticks)) };
        if (!row.figures) cells.resize(FirstExtra + extras.size(), "–");
        else
        {
            cells.insert(cells.end(), { instructionsText(row.figures->instructions), figure(row.figures->perCycle), std::format("{:.2f} GHz", row.figures->ghz) });
            for (const Extra& extra : extras) cells.push_back(figure(perThousand(row.totals, roles, extra.counter)));
        }
        return cells;
    }

    static double mostTicks(const std::vector<WorkRow>& rows)
    {
        double most = 1;
        for (const WorkRow& row : rows) most = std::max(most, row.ticks);
        return most;
    }

    // From the Running column on. share: length of the bar, compared with the row that ran most.
    static void drawWorkCells(const std::vector<std::string>& cells, double share, const std::string& widest)
    {
        ImGui::TableNextColumn();
        cellBar(share, palette().running, cells[Running], widest);
        for (size_t i = Instructions; i < cells.size(); ++i)
        {
            ImGui::TableNextColumn();
            cellNumber(cells[i]);
        }
    }

    void drawOwners(ViewContext& context, const HardwareData& data)
    {
        const Trace& trace = context.trace();
        const bool threads = data.scope.process.has_value();
        if (data.owners.empty())
        {
            emptyState("Nothing ran here", "Nothing in the selection used the CPU. Widen the time range or remove a filter.");
            return;
        }
        const std::vector<Extra> extras = extrasOf(trace);
        if (!setupWorkTable(threads ? "threads" : "processes", threads ? "Thread" : "Process", threads ? "TID" : "PID", extras)) return;
        auto nameOf = [&](const WorkRow& row) {
            if (!threads) return processLabel(trace.processes[row.index]);
            const std::string& name = trace.threads[row.index].name;
            return name.empty() ? threadOrigin(trace, row.index) : name;
        };
        auto idOf = [&](const WorkRow& row) { return threads ? trace.threads[row.index].tid : trace.processes[row.index].pid; };
        RowOrder& order = threads ? threadOrder_ : processOrder_;
        const auto& rows = order.sort(data.owners.size(), data_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const WorkRow &x = data.owners[a], &y = data.owners[b];
            if (column == Name) return nameOf(x) <=> nameOf(y);
            if (column == Id) return idOf(x) <=> idOf(y);
            return compareWorkRows(trace, extras, column, x, y);
        });
        auto cellsOf = [&](uint32_t row) {
            const WorkRow& owner = data.owners[row];
            const std::string name = nameOf(owner);
            return workCells(trace, extras, owner, name.empty() ? "no name" : name, std::to_string(idOf(owner)));
        };
        copy_.table(context, rows, cellsOf);
        const double most = mostTicks(data.owners);
        const std::string widest = formatMs(trace.ms((int64_t)most));
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const WorkRow& row = data.owners[rows[(size_t)i]];
                const bool selected = threads ? context.selection().thread == row.index : context.selection().process == row.index;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (selectableRow(row.index, selected))
                    context.select([threads, selected, index = row.index](Selection& s) {
                        if (threads) s.thread = selected ? std::nullopt : std::optional(index);
                        else s.process = index, s.thread.reset();
                    });
                const std::vector<std::string> cells = cellsOf(rows[(size_t)i]);
                if (nameOf(row).empty()) mutedText(cells[Name]);
                else cellText(cells[Name]);
                ImGui::TableNextColumn();
                cellNumber(cells[Id]);
                drawWorkCells(cells, row.ticks / most, widest);
            }
        endTable();
    }

    void drawCpus(ViewContext& context, const HardwareData& data)
    {
        const Trace& trace = context.trace();
        const std::vector<Extra> extras = extrasOf(trace);
        if (!setupWorkTable("cpus", "CPU", nullptr, extras)) return;
        const auto& rows = cpuOrder_.sort(data.cpus.size(), data_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            if (column <= Id) return a <=> b;
            return compareWorkRows(trace, extras, column, data.cpus[a], data.cpus[b]);
        });
        auto cellsOf = [&](uint32_t index) { return workCells(trace, extras, data.cpus[index], std::to_string(index), ""); };
        copy_.table(context, rows, cellsOf);
        const double most = mostTicks(data.cpus);
        const std::string widest = formatMs(trace.ms((int64_t)most));
        for (uint32_t index : rows)
        {
            const bool selected = context.selection().cpu == index;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (selectableRow(index, selected)) context.select([selected, index](Selection& s) { s.cpu = selected ? std::nullopt : std::optional(index); });
            const std::vector<std::string> cells = cellsOf(index);
            text(cells[Name]);
            ImGui::TableNextColumn();
            drawWorkCells(cells, data.cpus[index].ticks / most, widest);
        }
        endTable();
    }

    // ---- Code

    void drawCode(ViewContext& context, const HardwareData& data)
    {
        const Counters& counters = context.trace().counters;
        if (counters.sampledName.empty())
        {
            emptyState("Not recorded by function", "The processor had no counter to spare for sampling. The other tables do not need it.");
            return;
        }
        if (data.code.empty())
        {
            emptyState("No events here", "The selection caused too few of these events to be sampled. Widen the time range or remove a filter.");
            return;
        }
        const CounterRoles roles = rolesOf({ counters.sampledName });
        const std::string what = roles.cacheMisses == 0 ? "cache misses" : roles.branchMisses == 0 ? "branch misses" : counters.sampledName;
        std::string caption = std::format("{} samples of {}", formatCount(data.events), what);
        if (counters.sampledEvery) caption += std::format(", one every {}", formatCount(counters.sampledEvery));
        mutedText(caption + ". A function with a larger share of them than of the CPU time causes more than its part.");

        enum Column { Function, Events, CpuShare, Count, ColumnCount };
        if (!beginTable("code", ColumnCount, 520)) return;
        setupColumn("Function", 0);
        setupColumn("Events", 140, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("CPU time", 140, kNumeric);
        setupColumn("Samples", 80, kNumeric);
        tableHeaders({
            { Events, "Its part of all those that were sampled in the selection." },
            { CpuShare, "Its part of the CPU time of the selection, to compare the events with." },
            { Count, "How many of those events were sampled in it." } });
        const auto& rows = codeOrder_.sort(data.code.size(), data_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const EventCost &x = data.code[a], &y = data.code[b];
            return column == Function ? x.name <=> y.name : column == CpuShare ? x.cpuSamples <=> y.cpuSamples : x.events <=> y.events;
        });
        auto shareOf = [](uint64_t part, uint64_t whole) { return whole ? (double)part / (double)whole : 0; };
        copy_.table(context, rows, [&](uint32_t row) -> std::vector<std::string> {
            const EventCost& cost = data.code[row];
            return { cost.name, formatPercent(shareOf(cost.events, data.events), 1), formatPercent(shareOf(cost.cpuSamples, data.cpuSamples), 1), formatCount(cost.events) };
        });
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const EventCost& cost = data.code[rows[(size_t)i]];
                const bool selected = context.selection().function == cost.name;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (selectableRow(rows[(size_t)i], selected)) context.select([selected, name = cost.name](Selection& s) { s.function = selected ? std::nullopt : std::optional(name); });
                drawFunctionName(shortName(cost.name), splitName(cost.name).module);
                ImGui::TableNextColumn();
                const double events = shareOf(cost.events, data.events), cpu = shareOf(cost.cpuSamples, data.cpuSamples);
                cellBar(events, palette().accent, formatPercent(events, 1));
                ImGui::TableNextColumn();
                cellBar(cpu, palette().heat, formatPercent(cpu, 1));
                ImGui::TableNextColumn();
                cellNumber(formatCount(cost.events));
            }
        endTable();
    }

    // ---- Frames

    enum FrameColumn { Time, Length, Work, Usual, Rate, Speed, Cache, Branch, FrameColumnCount };

    // The texts of a row, by FrameColumn.
    static std::vector<std::string> cellsOf(const Trace& trace, const HardwareData& data, const FrameWorkRow& row)
    {
        auto known = [](const std::optional<double>& misses) { return misses ? figure(*misses) : std::string(); };
        return { formatTime(trace, trace.graphics.frames[row.frame].presentStart), formatMs(trace.ms(row.length)), instructionsText(row.figures.instructions),
            times(row.figures.instructions, data.usualFrame.instructions), figure(row.figures.perCycle), std::format("{:.2f} GHz", row.figures.ghz),
            known(row.figures.cacheMisses), known(row.figures.branchMisses) };
    }

    void drawFrames(ViewContext& context, const HardwareData& data)
    {
        const Trace& trace = context.trace();
        if (data.frames.empty())
        {
            emptyState("No frames here", data.presenter == kNoIndex ? "No program presented frames while recording."
                : "The chosen program presented no frames in this time range, or too little of them was counted.");
            return;
        }
        mutedText(std::format("The thread of {} that presents: {} instructions in the usual frame, {} per cycle at {:.2f} GHz.", trace.processes[data.presenter].name,
            instructionsText(data.usualFrame.instructions), figure(data.usualFrame.perCycle), data.usualFrame.ghz));

        const bool cache = data.frames[0].figures.cacheMisses.has_value(), branch = data.frames[0].figures.branchMisses.has_value();
        if (!beginTable("frames", FrameColumnCount, 960)) return;
        setupColumn("Time", 0);
        setupColumn("Frame", 100, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Instructions", 120, kNumeric);
        setupColumn("Of usual", 80, kNumeric);
        setupColumn("Per cycle", 80, kNumeric);
        setupColumn("Clock", 80, kNumeric);
        setupColumn("Cache misses / 1,000", 150, kNumeric | (cache ? 0 : ImGuiTableColumnFlags_Disabled));
        setupColumn("Branch misses / 1,000", 155, kNumeric | (branch ? 0 : ImGuiTableColumnFlags_Disabled));
        tableHeaders({
            { Time, "When the program handed the frame over, from the start of the capture." },
            { Length, "How long it took, from the frame before." },
            { Work, "How much work the thread that presents did in the frame. Waiting in a loop also counts as work." },
            { Usual, "Its instructions, compared with those of the usual frame." },
            { Rate, kPerCycleHelp },
            { Speed, kClockHelp },
            { Cache, kCacheHelp },
            { Branch, kBranchHelp } });
        const auto& rows = frameOrder_.sort(data.frames.size(), data_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const FrameWorkRow &x = data.frames[a], &y = data.frames[b];
            switch (column)
            {
            case Time:   return x.frame <=> y.frame;
            case Work:
            case Usual:  return x.figures.instructions <=> y.figures.instructions;
            case Rate:   return x.figures.perCycle <=> y.figures.perCycle;
            case Speed:  return x.figures.ghz <=> y.figures.ghz;
            case Cache:  return x.figures.cacheMisses <=> y.figures.cacheMisses;
            case Branch: return x.figures.branchMisses <=> y.figures.branchMisses;
            default:     return x.length <=> y.length;
            }
        });
        copy_.table(context, rows, [&](uint32_t row) { return cellsOf(trace, data, data.frames[row]); });
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) drawFrame(context, data, data.frames[rows[(size_t)i]]);
        endTable();
    }

    static void drawFrame(ViewContext& context, const HardwareData& data, const FrameWorkRow& row)
    {
        const bool selected = context.selection().frame == row.frame;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        // Does not change the range, because that would remove the other frames from the table.
        if (selectableRow(row.frame, selected)) context.select([selected, frame = row.frame](Selection& s) { s.frame = selected ? std::nullopt : std::optional(frame); });
        const std::vector<std::string> cells = cellsOf(context.trace(), data, row);
        cellText(cells[Time]);
        for (size_t i = Length; i < cells.size(); ++i)
            if (ImGui::TableNextColumn()) cellNumber(cells[i]);
    }

    ScopeHeader header_;
    Query<Scope, HardwareData> data_;
    RowOrder processOrder_, threadOrder_, cpuOrder_, codeOrder_, frameOrder_;
    TableCopy copy_;
    int table_ = 0;
};

const RegisterView registration{ { "hardware", "Hardware", DockArea::Bottom, 50, "What the counters of the processor say" }, makeView<HardwareView> };
}
}

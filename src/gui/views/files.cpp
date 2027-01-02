#include "analysis/cause_evidence.h"
#include "analysis/file_costs.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "base/text.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_scope.h"

#include <algorithm>
#include <format>

// The Files view: which files kept the disks busy, for which programs and for how long.
namespace kprof::gui
{
namespace
{
constexpr size_t kNamedPrograms = 6;

class FilesView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        if (trace.schedule.io.empty() && trace.fileCalls.empty())
        {
            emptyState("No disk activity in this capture", "Nothing used a disk, or the capture was recorded with \"Processor only\".");
            return;
        }
        const Selection& selection = context.selection();
        const Key key{ selection.range, selection.process, selection.thread };
        const Costs* costs = costs_.get(context.document(), key, UsesNames::No, [key](const AnalysisContext& c, std::stop_token stop) {
            const TimeRange limits = eventLimits(c.trace(), key.range);
            FileScope scope{ .t0 = limits.t0, .t1 = limits.t1, .thread = key.thread };
            if (key.process) scope.processes = { *key.process };
            Costs costs{ key, rowsOf(c.trace(), fileCosts(c.trace(), scope, stop)) };
            costs.summary = summaryOf(costs.rows);
            return costs;
        });

        std::vector<Notice> notices;
        if (!trace.fileNames)
            notices.push_back({ "File names were not recorded", "Only \"Everything\" records them, and only in captures made with this version or later.", true });
        const Key& shown = costs ? costs->key : key;
        header_.draw(context, describeScope(trace, { .range = shown.range, .process = shown.process, .thread = shown.thread }) + (costs ? costs->summary : ""), notices, costs_.stale(), [&] {
            copy_.button(context);
            ImGui::SameLine(0, px(8));
            if (searchBox("##search", "Find a file or program", query_, px(220))) ++filterVersion_;
        });
        if (!costs)
        {
            if (costs_.error().empty()) emptyState("Calculating…", "Adding up what each file took.");
            else emptyState("Calculation failed", costs_.error());
        }
        else if (costs->rows.empty()) emptyState("No disk activity here", "Nothing used a disk in this selection.");
        else drawFiles(context, costs->rows);
    }

private:
    struct Key
    {
        TimeRange range;
        std::optional<uint32_t> process, thread;
        bool operator==(const Key&) const = default;
    };
    struct Row
    {
        FileCost cost;
        std::string name, path, programs, allPrograms, disk;
        int64_t time() const { return std::max(cost.time, cost.faultTime); }
    };
    struct Costs
    {
        Key key;
        std::vector<Row> rows;
        std::string summary;                    // totals of all the files, shown after the scope
    };

    static std::string summaryOf(const std::vector<Row>& rows)
    {
        uint64_t read = 0, written = 0;
        for (const Row& row : rows) read += row.cost.readBytes, written += row.cost.writtenBytes;
        return (read ? " · " + sizeText(read) + " read" : "") + (written ? " · " + sizeText(written) + " written" : "");
    }

    static std::vector<Row> rowsOf(const Trace& trace, std::vector<FileCost> costs)
    {
        std::vector<Row> rows;
        for (FileCost& cost : costs)
        {
            Row row;
            row.name = cost.flush ? "Orders to store everything" : cost.file == kNoIndex ? "Unknown file" : fileTitle(trace, cost.file);
            if (cost.file != kNoIndex) row.path = narrow(trace.files[cost.file]);
            else if (cost.flush) row.path = "A program asked the disk to really store what it had only accepted so far.\nEverybody else who needs the disk may have to wait meanwhile.";
            for (size_t i = 0; i < cost.processes.size() && i < kNamedPrograms; ++i)
                row.allPrograms += (i ? "\n" : "") + processLabelWithPid(trace.processes[cost.processes[i]]);
            if (cost.processes.size() > kNamedPrograms) row.allPrograms += std::format("\nand {} more", cost.processes.size() - kNamedPrograms);
            if (!cost.processes.empty()) row.programs = processLabel(trace.processes[cost.processes[0]]) + (cost.processes.size() > 1 ? std::format(" and {} more", cost.processes.size() - 1) : "");
            row.disk = diskTitle(trace, cost.disk);
            row.cost = std::move(cost);
            rows.push_back(std::move(row));
        }
        return rows;
    }

    enum Column { Name, Program, Read, Written, Operations, Time, Worst, Calls, WorstCall, Faults, FaultTime, Disk, ColumnCount };

    void drawFiles(ViewContext& context, const std::vector<Row>& files)
    {
        const Trace& trace = context.trace();
        if (!beginTable("table", ColumnCount, 1480)) return;
        setupColumn("File", 0);
        setupColumn("Program", 160);
        setupColumn("Read", 75, kNumeric);
        setupColumn("Written", 75, kNumeric);
        setupColumn("Operations", 85, kNumeric);
        setupColumn("Disk time", 150, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Slowest", 85, kNumeric);
        setupColumn("Calls", 75, kNumeric);
        setupColumn("Slowest call", 95, kNumeric);
        setupColumn("Page faults", 85, kNumeric);
        setupColumn("Fault time", 85, kNumeric);
        setupColumn("Disk", 170);
        tableHeaders({
            { Read, "What came from the disk. What Windows already had in memory does not count." },
            { Operations, "Reads, writes and orders to store everything, of those that reached the disk." },
            { Time, "How long the disk took with them, added up: operations at the same time count in full." },
            { Worst, "The longest operation of the disk or page fault." },
            { Calls, "Times that a program asked Windows for something of the file: opening it, reading it, asking for its details. Most of them never reach a disk." },
            { WorstCall, "The longest of those calls, with the disk and anything in between, such as an antivirus." },
            { Faults, "Times that a program touched memory that had to be read from the file first, and stopped until it was." },
            { FaultTime, "How long they were stopped by that, added up." } });

        const uint64_t version = costs_.generation() * 1'000'003 + filterVersion_;
        const auto& sorted = order_.sort(files.size(), version, [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const Row &x = files[a], &y = files[b];
            switch (column)
            {
            case Name: return x.name <=> y.name;
            case Program: return x.programs <=> y.programs;
            case Read: return x.cost.readBytes <=> y.cost.readBytes;
            case Written: return x.cost.writtenBytes <=> y.cost.writtenBytes;
            case Operations: return x.cost.operations <=> y.cost.operations;
            case Worst: return x.cost.worst <=> y.cost.worst;
            case Faults: return x.cost.faults <=> y.cost.faults;
            case FaultTime: return x.cost.faultTime <=> y.cost.faultTime;
            case Calls: return x.cost.calls <=> y.cost.calls;
            case WorstCall: return x.cost.worstCall <=> y.cost.worstCall;
            case Disk: return x.disk <=> y.disk;
            default: return x.time() <=> y.time();
            }
        });
        const TextMatcher matcher(query_);
        std::vector<uint32_t> rows;
        for (uint32_t row : sorted)
            if (matcher.empty() || matcher.matches(files[row].name + " " + files[row].path + " " + files[row].allPrograms)) rows.push_back(row);
        copy_.table(context, rows, [&](uint32_t row) { return cellsOf(trace, files[row]); });
        if (rows.empty())
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cellText("No file or program matches");
        }

        int64_t most = 0;                       // the largest value, for the length of the bars
        for (const Row& file : files) most = std::max(most, file.cost.time);
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) drawRow(context, trace, files[rows[(size_t)i]], rows[(size_t)i], most);
        endTable();
    }

    // The texts of a row, by Column.
    static std::vector<std::string> cellsOf(const Trace& trace, const Row& row)
    {
        const FileCost& cost = row.cost;
        auto amount = [](uint64_t bytes) { return bytes ? sizeText(bytes) : std::string(); };
        auto lasted = [&](int64_t ticks) { return ticks ? formatDuration(trace, ticks) : std::string(); };
        return { row.name, row.programs, amount(cost.readBytes), amount(cost.writtenBytes), cost.operations ? formatCount(cost.operations) : "", lasted(cost.time), lasted(cost.worst),
            cost.calls ? formatCount(cost.calls) : "", lasted(cost.worstCall), cost.faults ? formatCount(cost.faults) : "", lasted(cost.faultTime), row.disk };
    }

    struct Moment
    {
        TimeRange range;
        uint32_t thread;
    };
    // The slowest access of the disk or, if the disk was hardly involved, the slowest call of a program.
    static std::optional<Moment> slowestOf(const Trace& trace, const FileCost& cost)
    {
        if (cost.slowestCall < trace.fileCalls.size() && (cost.worstIo >= trace.schedule.io.size() || cost.worstCall > 2 * std::max(cost.worst, cost.faultTime)))
        {
            const FileCall& call = trace.fileCalls[cost.slowestCall];
            return Moment{ { call.t0, std::max(call.t1, call.t0 + 1) }, call.thread };
        }
        if (cost.worstIo >= trace.schedule.io.size()) return {};
        const IoOperation& io = trace.schedule.io[cost.worstIo];
        return Moment{ { io.t0, std::max(io.t1, io.t0 + 1) }, io.thread };
    }

    static void drawRow(ViewContext& context, const Trace& trace, const Row& row, uint32_t id, int64_t most)
    {
        const FileCost& cost = row.cost;
        const std::vector<std::string> cells = cellsOf(trace, row);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const std::optional<Moment> slowest = slowestOf(trace, cost);
        if (selectableRow(id, false) && slowest)
        {
            context.select([range = slowest->range, thread = slowest->thread, process = slowest->thread < trace.threads.size() ? trace.threads[slowest->thread].process : kNoIndex](Selection& s) {
                s.range = range;
                s.frame.reset();
                s.thread = thread != kNoIndex ? std::optional(thread) : std::nullopt;
                s.process = process != kNoIndex ? std::optional(process) : std::nullopt;
            });
        }
        tooltip((row.path.empty() ? "" : row.path + "\n") + "Click to go to its slowest moment.");
        cellText(cells[Name]);
        ImGui::TableNextColumn();
        cellText(cells[Program]);
        if (cost.processes.size() > 1) tooltip(row.allPrograms);
        ImGui::TableNextColumn();
        cellNumber(cells[Read]);
        ImGui::TableNextColumn();
        cellNumber(cells[Written]);
        ImGui::TableNextColumn();
        cellNumber(cells[Operations]);
        ImGui::TableNextColumn();
        cellBar(most > 0 ? (double)cost.time / (double)most : 0, palette().disk, cells[Time], "999.99 ms");
        tooltip("Added up over all its operations: several at once count several times.");
        ImGui::TableNextColumn();
        cellNumber(cells[Worst]);
        ImGui::TableNextColumn();
        cellNumber(cells[Calls]);
        tooltip(std::format("Times that a program asked Windows for something of this file: opening it, reading it, asking for its details…{}", cost.failedCalls ? std::format("\n{} of them failed.", formatCount(cost.failedCalls)) : ""));
        ImGui::TableNextColumn();
        cellNumber(cells[WorstCall]);
        if (cost.slowestCall < trace.fileCalls.size())
            tooltip(std::format("{}, at {}.\nIf it is much longer than what the disk took, something else held it up: an antivirus that looked at the file first, or another program that had it.",
                callText(trace.fileCalls[cost.slowestCall].kind), formatTime(trace, trace.fileCalls[cost.slowestCall].t0)));
        ImGui::TableNextColumn();
        cellNumber(cells[Faults]);
        tooltip("Times that a program touched memory that had to be read from this file first, and stopped until it was.");
        ImGui::TableNextColumn();
        cellNumber(cells[FaultTime]);
        ImGui::TableNextColumn();
        cellText(cells[Disk]);
    }

    ScopeHeader header_;
    Query<Key, Costs> costs_;
    RowOrder order_;
    TableCopy copy_;
    std::string query_;
    uint32_t filterVersion_ = 0;
};

const RegisterView registration{ { "files", "Files", DockArea::Bottom, 45, "What was read from and written to the disks, and which files took long to open" }, makeView<FilesView> };
}
}

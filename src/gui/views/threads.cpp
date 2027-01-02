#include "analysis/culprit_names.h"
#include "analysis/formatters.h"
#include "analysis/process_label.h"
#include "analysis/thread_use.h"
#include "gui/theme.h"
#include "gui/view.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_scope.h"

#include <algorithm>
#include <format>

// The Threads view: the priority of each thread, the CPUs that it may use, how long it lacked one and who took it.
namespace kprof::gui
{
namespace
{
constexpr char kBaseHelp[] = "The priority that the program chose, from 0 to 31. A thread that is ready takes the CPU from one with a lower priority. Threads of equal priority take turns.";
constexpr char kRealHelp[] = "The priority that the thread had when it entered a CPU. It can be higher than the base one: Windows raises it for a while, for example when something that the "
    "thread was waiting for arrives, and for as long as it runs in threads that asked for it to play sound or draw on time (MMCSS).";

class ThreadsView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        if (trace.schedule.runs.empty())
        {
            emptyState("Nothing to show about threads", "This capture has no context switches, which say when each thread ran and with which priority.");
            return;
        }
        const TimeRange range = context.selection().range;
        const std::vector<ThreadUse>* uses = uses_.get(context.document(), range, UsesNames::No,
            [range](const AnalysisContext& c, std::stop_token stop) { return threadUses(c.trace(), range.t0, range.t1, stop); });
        // The chosen thread does not hide the others: it is only highlighted.
        const std::optional<uint32_t> process = context.selection().process;
        header_.draw(context, describeScope(trace, { .range = range, .process = process }), {}, uses_.stale(), [&] {
            copy_.button(context);
            ImGui::SameLine(0, px(8));
            if (searchBox("##search", "Find a thread", query_, px(200))) listed_ = 0;
        });
        if (!uses)
        {
            if (uses_.error().empty()) emptyState("Calculating…", "Adding up what each thread got of the CPUs.");
            else emptyState("Calculation failed", uses_.error());
            return;
        }
        list(trace, *uses, process);
        if (!active_)
        {
            emptyState("Nothing ran here", "No thread in the selection used the CPU or waited for one. Widen the time range or remove a filter.");
            return;
        }
        drawTable(context, *uses);
    }

private:
    // Which threads are listed, again only when something that decides it changes.
    void list(const Trace& trace, const std::vector<ThreadUse>& uses, std::optional<uint32_t> process)
    {
        if (listed_ == uses_.generation() && process == process_) return;
        listed_ = uses_.generation();
        process_ = process;
        ++version_;
        threads_.clear();
        active_ = false;
        const TextMatcher matcher(query_);
        for (const ThreadUse& use : uses)
        {
            if (!isKnownThread(trace, use.thread) || trace.threads[use.thread].tid == 0 || (!use.running && !use.ready)) continue;
            if (process && trace.processOf(use.thread) != *process) continue;
            active_ = true;
            if (matcher.empty() || matcher.matches(std::format("{} {} {}", nameOf(trace, use.thread), trace.threads[use.thread].tid, programOf(trace, use.thread)))) threads_.push_back(use.thread);
        }
    }

    static std::string programOf(const Trace& trace, uint32_t thread)
    {
        const uint32_t process = trace.processOf(thread);
        return process < trace.processes.size() ? processLabel(trace.processes[process]) : std::string();
    }
    // For one without a name, the file that it started in.
    static std::string nameOf(const Trace& trace, uint32_t thread)
    {
        const std::string& name = trace.threads[thread].name;
        return name.empty() ? startModuleName(trace, thread) : name;
    }

    enum Column { Name, Id, Running, Base, Real, Cpus, Ready, Taken, Taker, ColumnCount };

    static std::string takerText(const Trace& trace, const std::vector<ThreadUse>& uses, const ThreadUse& use)
    {
        if (use.taker == kNoIndex) return {};
        const auto& priority = uses[use.taker].priority;
        return std::format("{}: {}{}", countText(use.takerTimes, "time", "times"), threadSubject(trace, trace.processOf(use.thread), use.taker, false), priority ? std::format(", priority {}", priority->usual) : "");
    }

    // The texts of a row, by Column.
    static std::vector<std::string> cellsOf(const Trace& trace, const std::vector<ThreadUse>& uses, uint32_t index)
    {
        const Thread& thread = trace.threads[index];
        const ThreadUse& use = uses[index];
        auto known = [](std::string value) { return value.empty() ? std::string("–") : value; };
        const std::string name = nameOf(trace, index);
        return { name.empty() ? "no name" : name, std::to_string(thread.tid), formatMs(trace.ms(use.running)), known(basePriorityText(thread)), known(realPriorityText(use.priority)),
            affinityChanged(trace, index) ? "it changed" : known(allowedCpusText(trace, index)), formatMs(trace.ms(use.ready)), formatCount(use.preempted), takerText(trace, uses, use) };
    }

    static std::partial_ordering compareRows(const Trace& trace, int column, const ThreadUse& a, const ThreadUse& b)
    {
        const Thread &x = trace.threads[a.thread], &y = trace.threads[b.thread];
        auto usual = [](const ThreadUse& use) { return use.priority ? (int)use.priority->usual : -1; };
        switch (column)
        {
        case Name:  return nameOf(trace, a.thread) <=> nameOf(trace, b.thread);
        case Id:    return x.tid <=> y.tid;
        case Base:  return x.lastBasePriority <=> y.lastBasePriority;
        case Real:  return usual(a) <=> usual(b);
        case Cpus:  return allowedCpus(trace, a.thread) <=> allowedCpus(trace, b.thread);
        case Ready: return a.ready <=> b.ready;
        case Taken:
        case Taker: return a.preempted <=> b.preempted;
        default:    return a.running <=> b.running;
        }
    }

    void drawTable(ViewContext& context, const std::vector<ThreadUse>& uses)
    {
        const Trace& trace = context.trace();
        if (!beginTable("threads", ColumnCount, 1500)) return;
        setupColumn("Thread", 0);
        setupColumn("TID", 60, kNumeric);
        setupColumn("CPU time", 130, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Base priority", 95, kNumeric);
        setupColumn("Real priority", 105, kNumeric);
        setupColumn("CPUs it may use", 125);
        setupColumn("Ready, no CPU", 110, kNumeric);
        setupColumn("CPU taken", 85, kNumeric);
        setupColumn("Most often by", 390);
        tableHeaders({
            { Base, kBaseHelp },
            { Real, kRealHelp },
            { Cpus, "The CPUs that its affinity allows." },
            { Ready, "Time that it could have run but had no CPU." },
            { Taken, "Times that another thread took its CPU before it was done." },
            { Taker, "The thread that took its CPU the most times, and the priority that one usually runs at." } });
        const auto& rows = order_.sort(threads_.size(), version_, [&](int column, uint32_t a, uint32_t b) { return compareRows(trace, column, uses[threads_[a]], uses[threads_[b]]); });
        copy_.table(context, rows, [&](uint32_t row) { return cellsOf(trace, uses, threads_[row]); });
        if (rows.empty())
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(Name);
            cellText("No thread has that name");
        }
        int64_t most = 1;
        for (uint32_t thread : threads_) most = std::max(most, uses[thread].running);
        const std::string widest = formatMs(trace.ms(most));
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t thread = threads_[rows[(size_t)i]];
                drawRow(context, cellsOf(trace, uses, thread), uses[thread], (double)uses[thread].running / (double)most, widest);
            }
        endTable();
    }

    void drawRow(ViewContext& context, const std::vector<std::string>& cells, const ThreadUse& use, double share, const std::string& widest) const
    {
        const Trace& trace = context.trace();
        const Thread& thread = trace.threads[use.thread];
        const bool selected = context.selection().thread == use.thread;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (selectableRow(use.thread, selected)) context.select([selected, index = use.thread](Selection& s) { s.thread = selected ? std::nullopt : std::optional(index); });
        if (!process_) drawFunctionName(cells[Name], programOf(trace, use.thread));
        else if (thread.name.empty()) mutedText(cells[Name]);
        else cellText(cells[Name]);
        ImGui::TableNextColumn();
        cellNumber(cells[Id]);
        ImGui::TableNextColumn();
        cellBar(share, palette().running, cells[Running], widest);
        ImGui::TableNextColumn();
        cellNumber(cells[Base]);
        std::string set;
        for (const std::string& line : prioritiesSetText(trace, use.thread)) set += (set.empty() ? "" : "\n") + line;
        if (!set.empty()) tooltip(set);
        else if (thread.basePriority != thread.lastBasePriority) tooltip("It changed while recording: the first time that Windows listed the thread, and the last.");
        ImGui::TableNextColumn();
        cellNumber(cells[Real]);
        if (use.priority) tooltip("The one that it ran at the longest, and between which ones it went if there were several.");
        ImGui::TableNextColumn();
        cellText(cells[Cpus]);
        tooltip(cells[Cpus] == "–" ? "Its affinity is not known: it was not recorded, or this PC has more than one group of processors."
            : affinityChanged(trace, use.thread) ? "Its affinity, which says the CPUs that it may use, was not the same all the time. When it changed is not recorded."
            : "According to its affinity. Programs have other ways of choosing CPUs (CPU Sets), which are not recorded.");
        ImGui::TableNextColumn();
        cellNumber(cells[Ready]);
        ImGui::TableNextColumn();
        cellNumber(cells[Taken]);
        ImGui::TableNextColumn();
        cellText(cells[Taker]);
    }

    ScopeHeader header_;
    Query<TimeRange, std::vector<ThreadUse>> uses_;
    std::vector<uint32_t> threads_;         // those listed, as indices into Trace::threads
    bool active_ = false;                   // some thread would be listed without the search
    uint64_t listed_ = 0, version_ = 0;     // the generation of uses_ that threads_ comes from, and how many times it has changed
    std::optional<uint32_t> process_;
    RowOrder order_;
    TableCopy copy_;
    std::string query_;
};

const RegisterView registration{ { "threads", "Threads", DockArea::Bottom, 42, "The priority of each thread, the CPUs it may use and who takes its place" }, makeView<ThreadsView> };
}
}

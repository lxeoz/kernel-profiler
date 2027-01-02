#include "cli/counter_report.h"
#include "analysis/culprit_names.h"
#include "analysis/event_costs.h"
#include "analysis/process_label.h"
#include "analysis/work_change.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>

namespace kprof::cli
{
namespace
{
// The columns that every table has in common.
class FigureColumns
{
public:
    explicit FigureColumns(const Trace& trace) : trace_(trace), roles_(rolesOf(trace.counters.names))
    {
        for (size_t i = 0; i < trace.counters.names.size(); ++i)
            if ((int)i != roles_.cycles && (int)i != roles_.instructions) perThousand_.push_back(i);
    }

    void header() const
    {
        printf(" %10s %7s %8s %10s", "CPU ms", "GHz", "instr/cy", "Minstr");
        for (size_t i : perThousand_) printf(" %*s", width(i), title(i).c_str());
    }
    void row(const CounterTotals& totals) const
    {
        printf(" %10.2f", trace_.ms((int64_t)totals.ticks));
        const std::optional<WorkFigures> figures = figuresOf(trace_, totals);
        if (figures) printf(" %7.2f %8.2f %10.1f", figures->ghz, figures->perCycle, figures->instructions / 1e6);
        else printf(" %7s %8s %10s", "-", "-", "-");
        for (size_t i : perThousand_)
            if (figures) printf(" %*.2f", width(i), kprof::perThousand(totals, roles_, i));
            else printf(" %*s", width(i), "-");
    }
    bool any() const { return !perThousand_.empty(); }

private:
    std::string title(size_t i) const
    {
        return printable((int)i == roles_.cacheMisses ? "cache miss" : (int)i == roles_.branchMisses ? "branch miss" : trace_.counters.names[i]) + "/1k";
    }
    int width(size_t i) const { return (int)std::max<size_t>(title(i).size(), 8); }

    const Trace& trace_;
    CounterRoles roles_;
    std::vector<size_t> perThousand_;
};
}

void printCounters(const Trace& trace, const CpuUsage& usage, const CounterUsage& counted, size_t rows)
{
    if (!trace.counters.recorded()) return;
    const FigureColumns columns(trace);
    printf("\n== Hardware counters ==\n  GHz: clock speed while running. instr/cy: instructions per cycle, the more the faster.%s\n",
        columns.any() ? " /1k: for every 1,000 instructions." : "");
    if (trace.counters.disturbedCpus)
        printf("  WARNING: another program changed the counters of %u CPUs while recording: they are left out.\n", trace.counters.disturbedCpus);

    printf("\n  %7s", "PID");
    columns.header();
    printf("  process\n");
    bool missing = false;
    for (const ProcessUsage& p : std::span(usage.processes).first(std::min(rows, usage.processes.size())))
    {
        CounterTotals totals;
        for (uint32_t thread : p.threads) totals += counted.threads[thread];
        missing |= totals.ticks > 0 && !figuresOf(trace, totals);
        printf("  %7u", trace.processes[p.process].pid);
        columns.row(totals);
        printf("  %s\n", printable(processLabel(trace.processes[p.process])).c_str());
    }
    if (missing) printf("  -: hardly counted. The processor does not count what a virtual machine does.\n");

    printf("\n  %7s", "CPU");
    columns.header();
    printf("\n");
    for (size_t cpu = 0; cpu < counted.cpus.size(); ++cpu)
    {
        printf("  %7zu", cpu);
        columns.row(counted.cpus[cpu]);
        printf("\n");
    }
}

void printProcessCounters(const Trace& trace, const ProcessUsage& process, const CounterUsage& counted, FrameNamer& namer, size_t rows)
{
    if (!trace.counters.recorded()) return;
    const FigureColumns columns(trace);
    printf("\n  Hardware counters by thread\n  %7s", "TID");
    columns.header();
    printf("  name\n");
    for (uint32_t index : std::span(process.threads).first(std::min(rows, process.threads.size())))
    {
        if (counted.threads[index].ticks <= 0) break;       // sorted by CPU, highest first
        printf("  %7u", trace.threads[index].tid);
        columns.row(counted.threads[index]);
        const std::string& name = trace.threads[index].name;
        printf("  %s\n", printable(name.empty() ? threadOrigin(trace, index) : name).c_str());
    }

    std::vector<uint32_t> events;
    for (uint32_t i = 0; i < trace.counters.samples.size(); ++i)
        if (trace.threads[trace.counters.samples[i].thread].process == process.process) events.push_back(i);
    if (events.empty()) return;
    const std::vector<EventCost> costs = eventCosts(trace, events, process.samples, namer);
    printf("\n  Code behind %s: %zu samples", printable(trace.counters.sampledName).c_str(), events.size());
    if (trace.counters.sampledEvery) printf(", one every %u", trace.counters.sampledEvery);
    printf("\n  %8s %8s  %s\n", "events%", "CPU%", "function");
    for (const EventCost& c : std::span(costs).first(std::min(rows, costs.size())))
        printf("  %7.2f%% %7.2f%%  %s\n", 100.0 * c.events / (double)events.size(),
            process.samples.empty() ? 0 : 100.0 * c.cpuSamples / (double)process.samples.size(), printable(c.name).c_str());
}

void printGameWork(const Trace& trace, uint32_t process)
{
    const std::optional<GameWork> work = gameWork(trace, process);
    if (!work) return;
    printf("  Work: %s instructions per frame, %.2f per cycle at %.2f GHz", instructionsText(work->instructionsPerFrame).c_str(), work->total.perCycle, work->total.ghz);
    if (work->total.cacheMisses) printf(", %.2f cache misses for every 1,000", *work->total.cacheMisses);
    printf("\n");
}
}

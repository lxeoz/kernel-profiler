#include "cli/text_report.h"
#include "analysis/culprit_names.h"
#include "analysis/diagnosis_text.h"
#include "analysis/function_costs.h"
#include "analysis/interrupt_costs.h"
#include "analysis/known_software.h"
#include "analysis/moment.h"
#include "analysis/process_label.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <functional>

// Names always go in the last column. printf pads by counting bytes, so a name with non-ASCII
// characters, which take several bytes in UTF-8, would misalign the columns after it.
namespace kprof::cli
{
namespace
{
// Below this, warn that the samples do not represent the process's CPU time.
constexpr double kLowSampling = 0.5;
constexpr double kMinCapacityToWarn = 0.01;
constexpr size_t kAlwaysShownByMax = 3;

double percent(double part, double whole)
{
    return whole > 0 ? 100 * part / whole : 0;
}

double micros(const Trace& trace, int64_t ticks)
{
    return trace.ms(ticks) * 1000;
}

void printFunctions(const char* title, const std::vector<FunctionCost>& costs, size_t samples)
{
    printf("\n  %s\n  %8s %8s %8s %8s  %s\n", title, "self%", "self", "total%", "total", "function");
    for (const FunctionCost& f : costs)
        printf("  %7.2f%% %8u %7.2f%% %8u  %s\n", percent(f.self, (double)samples), f.self,
            percent(f.total, (double)samples), f.total, printable(f.name).c_str());
}

void printThreads(const Trace& trace, std::span<const uint32_t> threads)
{
    printf("\n  Threads\n  %7s %10s %9s %12s %12s  %s\n", "TID", "CPU ms", "switches", "avg wait", "max wait", "name");
    for (uint32_t index : threads)
    {
        const Thread& thread = trace.threads[index];
        if (!thread.running) break;     // sorted by CPU, highest first
        double average = thread.readyCount ? micros(trace, thread.readyTotal) / thread.readyCount : 0;
        printf("  %7u %10.2f %9u %9.1f us %9.1f us  %s\n", thread.tid, trace.ms(thread.running), thread.switchesIn,
            average, micros(trace, thread.readyMax), printable(thread.name.empty() ? threadOrigin(trace, index) : thread.name).c_str());
    }
}
}

void printLosses(const Trace& trace, FILE* out)
{
    if (const std::string missing = missingDataText(trace); !missing.empty()) fprintf(out, "WARNING: %s\n", missing.c_str());
    if (const std::string piece = pieceText(trace); !piece.empty()) fprintf(out, "%s\n", piece.c_str());
}

void printOverview(const Trace& trace, const CpuUsage& usage, size_t rows)
{
    char rate[32] = "at a rate that changed";
    if (!trace.mixedIntervals) snprintf(rate, sizeof(rate), "every %.3f ms", trace.sampleMs());
    printf("Duration %.2f s, %u logical CPUs, %zu samples %s, %.1f%% with stack\n",
        trace.seconds(), trace.cpus, trace.samples.size(), rate,
        percent((double)usage.samplesWithStack, (double)trace.samples.size()));
    printLosses(trace);
    if (trace.mixedIntervals)
        printf("WARNING: another program changed the sampling rate while recording: sample counts and their percentages are not proportional to time.\n");

    if (usage.estimated) printf("WARNING: %s\n", std::string(kEstimatedUsage).c_str());

    const double capacity = (double)usage.capacity;
    const auto shown = std::span(usage.processes).first(std::min(rows, usage.processes.size()));

    printf("\n== Processes ==\n  %7s %10s %7s %9s  %s\n", "PID", "CPU ms", "CPU%", "samples", "process");
    for (const ProcessUsage& p : shown)
        printf("  %7u %10.2f %6.2f%% %9zu  %s\n", trace.processes[p.process].pid, trace.ms(p.running),
            percent((double)p.running, capacity), p.samples.size(), printable(processLabel(trace.processes[p.process])).c_str());
    printf("  Idle: %.2f%% (%zu idle samples fell inside a DPC or ISR)\n",
        percent((double)usage.idle, capacity), usage.idleSamplesInInterrupt);

    if (trace.mixedIntervals) return;       // the number of samples expected is not known
    // CPU time inside a virtual machine produces no samples on the host.
    for (const ProcessUsage& p : shown)
        if (double ratio = p.sampledRatio(trace); (double)p.running > kMinCapacityToWarn * capacity && ratio < kLowSampling)
            printf("  Note: only %.0f%% of the CPU time of %s was sampled (normal for virtual machines).\n",
                100 * ratio, printable(processLabel(trace.processes[p.process])).c_str());
}

void printGroup(const Trace& trace, const CpuUsage& usage, std::span<const ProcessUsage* const> processes)
{
    int64_t running = 0;
    size_t samples = 0;
    for (const ProcessUsage* p : processes)
    {
        running += p->running;
        samples += p->samples.size();
    }
    printf("\n%zu processes match: %.2f ms of CPU in total (%.2f%%), %zu samples\n", processes.size(),
        trace.ms(running), percent((double)running, (double)usage.capacity), samples);
}

void printInterrupts(const Trace& trace, FrameNamer& namer, size_t rows)
{
    std::vector<InterruptCost> costs = interruptCosts(trace, namer);
    printf("\n== DPCs and ISRs ==\n  %4s %8s %9s %9s %9s %9s %9s %8s %9s %11s  %s\n", "type", "count", "total ms", "median us", "p99 us",
        "max us", "dev us", ">100 us", "every ms", "CPU", "routine");

    // A rare but very long routine matters even if its total is small, so the worst ones are always shown.
    std::vector<size_t> shown;
    for (size_t i = 0; i < costs.size(); ++i) shown.push_back(i);
    std::ranges::stable_sort(shown, std::greater{}, [&](size_t i) { return costs[i].longest; });
    shown.resize(std::min(kAlwaysShownByMax, shown.size()));
    for (size_t i = 0; i < std::min(rows, costs.size()); ++i) shown.push_back(i);
    std::ranges::sort(shown);
    shown.erase(std::ranges::unique(shown).begin(), shown.end());

    for (size_t i : shown)
    {
        const InterruptCost& c = costs[i];
        auto busiest = std::ranges::max_element(c.countByCpu);
        char cpu[32];
        snprintf(cpu, sizeof(cpu), "%zu (%.0f%%)", (size_t)(busiest - c.countByCpu.begin()), percent(*busiest, c.count));
        printf("  %4s %8u %9.2f %9.2f %9.2f %9.2f %9.2f %8u %9.3f %11s  %s\n", c.isr ? "ISR" : "DPC", c.count, trace.ms(c.exclusive),
            micros(trace, c.median), micros(trace, c.p99), micros(trace, c.longest), c.deviation * 1e6 / (double)trace.frequency,
            c.over100us, trace.ms(c.interval), cpu, printable(withLabel(c.routine, knownModule(std::string_view(c.routine).substr(0, c.routine.find('!'))))).c_str());
    }
    if (shown.size() < costs.size()) printf("  ... and %zu more routines (-n shows more rows)\n", costs.size() - shown.size());

    if (trace.interrupts.empty()) return;
    const double wall = (double)(trace.end - trace.start);
    printf("\n  By CPU\n  %5s %9s %9s %9s %9s %8s\n", "CPU", "DPC ms", "DPC", "ISR ms", "ISR", "time%");
    std::vector<CpuInterruptLoad> cpus = interruptsByCpu(trace);
    for (size_t i = 0; i < cpus.size(); ++i)
        printf("  %5zu %9.2f %9u %9.2f %9u %7.2f%%\n", i, trace.ms(cpus[i].dpc), cpus[i].dpcCount, trace.ms(cpus[i].isr),
            cpus[i].isrCount, percent((double)(cpus[i].dpc + cpus[i].isr), wall));
}

void printProcess(const Trace& trace, const ProcessUsage& process, FrameNamer& namer, size_t rows)
{
    const Process& info = trace.processes[process.process];
    printf("\n== %s (PID %u): %zu samples ==\n", printable(processLabel(info)).c_str(), info.pid, process.samples.size());
    if (!process.samples.empty())
    {
        size_t interrupted = std::ranges::count_if(process.samples, [&](uint32_t i) { return trace.samples[i].inInterrupt; });
        if (interrupted)
            printf("  %.1f%% of the samples are DPCs or ISRs that interrupted the process, not its own work\n",
                percent((double)interrupted, (double)process.samples.size()));
        std::vector<FunctionCost> costs = functionCosts(trace, process.samples, namer);
        printFunctions("By self time", topBySelf(costs, rows), process.samples.size());
        printFunctions("By total time (includes callees)", topByTotal(std::move(costs), rows), process.samples.size());
    }
    printThreads(trace, std::span(process.threads).first(std::min(rows, process.threads.size())));
}
}

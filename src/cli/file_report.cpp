#include "cli/file_report.h"
#include "analysis/cause_evidence.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "base/text.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <set>

namespace kprof::cli
{
namespace
{
// Calls that took long without the disk being busy, so none of the disk figures shows them.
void printSlowCalls(const Trace& trace, std::span<const FileCost> costs, size_t rows, bool paths)
{
    constexpr double kSlowMs = 1;
    std::vector<const FileCost*> slow;
    for (const FileCost& cost : costs)
        if (cost.slowestCall != kNoIndex && trace.ms(cost.worstCall) >= kSlowMs && cost.worstCall > 2 * std::max(cost.worst, cost.faultTime)) slow.push_back(&cost);
    if (slow.empty()) return;
    std::ranges::stable_sort(slow, std::greater{}, [](const FileCost* c) { return c->worstCall; });
    printf("\n== Slow without the disk being the reason ==\n  %9s %10s  %s\n", "second", "ms", "what");
    for (const FileCost* cost : std::span(slow).first(std::min(rows, slow.size())))
    {
        const FileCall& call = trace.fileCalls[cost->slowestCall];
        const uint32_t process = call.thread < trace.threads.size() ? trace.threads[call.thread].process : kNoIndex;
        const std::string name = paths ? narrow(trace.files[cost->file]) : fileTitle(trace, cost->file);
        printf("  %9.3f %10.2f  %s\n", trace.ms(call.t0 - trace.start) / 1000, trace.ms(cost->worstCall),
            printable(std::format("{}: {} {}{}", process == kNoIndex ? "(unknown)" : processLabel(trace.processes[process]), callText(call.kind), name, call.failed ? " (failed)" : "")).c_str());
    }
    printf("  An antivirus that looks at the file first, or another program that has it, look like this.\n");
}
}

void printFiles(const Trace& trace, std::span<const FileCost> costs, size_t rows, bool paths)
{
    if (!trace.fileNames && !trace.schedule.io.empty()) printf("Note: this capture has no file names. Only the diagnose profile records them.\n");
    if (costs.empty())
    {
        printf(trace.fileCalls.empty() ? "Nothing used a disk.\n" : "Nothing used a file.\n");
        return;
    }
    printf("\n== Files, by disk time ==\n  %9s %9s %7s %10s %10s %7s %10s %5s %7s %10s  %s\n", "read", "written", "ops", "disk ms", "worst ms", "faults", "fault ms", "disk", "calls", "worst ms", "file: programs");
    std::set<uint32_t> disks;
    for (const FileCost& cost : costs.first(std::min(rows, costs.size())))
    {
        std::string name = cost.flush ? "(orders to store everything)" : cost.file == kNoIndex ? "(unknown file)"
            : paths ? narrow(trace.files[cost.file]) : fileTitle(trace, cost.file);
        std::string programs;
        for (size_t i = 0; i < std::min<size_t>(cost.processes.size(), 3); ++i) programs += (i ? ", " : ": ") + processLabel(trace.processes[cost.processes[i]]);
        if (cost.processes.size() > 3) programs += std::format(" and {} more", cost.processes.size() - 3);
        if (cost.disk != kNoIndex) disks.insert(cost.disk);
        printf("  %9s %9s %7u %10.2f %10.2f %7u %10.2f %5s %7u %10.2f  %s\n", sizeText(cost.readBytes).c_str(), sizeText(cost.writtenBytes).c_str(), cost.operations, trace.ms(cost.time),
            trace.ms(cost.worst), cost.faults, trace.ms(cost.faultTime), cost.disk == kNoIndex ? "" : std::to_string(cost.disk).c_str(), cost.calls, trace.ms(cost.worstCall), printable(name + programs).c_str());
    }
    if (costs.size() > rows) printf("  ... and %zu more files (-n shows more rows)\n", costs.size() - rows);
    printSlowCalls(trace, costs, rows, paths);
    if (!disks.empty()) printf("\n");
    for (uint32_t disk : disks) printf("  Disk %u: %s\n", disk, printable(diskTitle(trace, disk)).c_str());
}
}

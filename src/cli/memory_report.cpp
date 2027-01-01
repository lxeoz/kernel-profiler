#include "cli/memory_report.h"
#include "analysis/diagnosis_text.h"
#include "analysis/idle_states.h"
#include "analysis/system_series.h"
#include "base/text.h"
#include "cli/gpu_report.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>

namespace kprof::cli
{
namespace
{
bool wanted(std::span<const uint32_t> processes, uint32_t process) { return processes.empty() || std::ranges::contains(processes, process); }
std::string amount(uint64_t bytes) { return bytes ? sizeText(bytes) : "-"; }

void printPc(const Trace& trace, TickRange range)
{
    const uint64_t total = totalMemory(trace);
    if (const auto inUse = memoryInUse(trace).within(range.t0, range.t1))
        printf("  Memory in use: %s to %s of %s; at least %s available%s.\n", sizeText(inUse->least).c_str(), sizeText(inUse->most).c_str(), sizeText(total).c_str(),
            sizeText(total - inUse->most).c_str(), total - inUse->most < lowMemory(trace) ? ", which is hardly anything" : "");
    const ProcessorSeries processor = processorSeries(trace);
    if (const auto speed = processor.speed.within(range.t0, range.t1))
        printf("  Speed of the processor: %s to %s on average for all the CPUs; its normal one is %s.\n", speedText(trace, speed->least).c_str(), speedText(trace, speed->most).c_str(), speedText(trace, 100).c_str());
    if (const auto parked = processor.parked.within(range.t0, range.t1); parked && parked->most) printf("  Parked CPUs: up to %llu of %u.\n", (unsigned long long)parked->most, trace.cpus);
    int64_t limited = 0;
    uint32_t lowest = 100;
    for (const LimitSpan& span : processor.limits)
        if (const int64_t length = std::min(span.t1, range.t1) - std::max(span.t0, range.t0); length > 0) limited += length, lowest = std::min(lowest, span.percent);
    // State 0 is the lightest one. Every pause goes through it, so it says nothing.
    for (const IdleWakeups& wakeups : idleWakeups(trace))
        if (wakeups.state) printf("  CPUs %s woke up %s: whoever was waiting got in after %s, at worst %s.\n", idleStateText(wakeups.state).c_str(), countText(wakeups.count, "time", "times").c_str(),
            timeText(trace, wakeups.median).c_str(), timeText(trace, wakeups.worst).c_str());
    if (limited) printf("  Processor held back for %.1f s, down to %u%% of its normal speed.\n", trace.ms(limited) / 1000, lowest);
    printGraphicsCards(trace, range);
}
}

void printMemory(const Trace& trace, TickRange range, std::span<const uint32_t> processes, size_t rows)
{
    if (trace.system.memory.empty() && trace.system.processMemory.empty() && trace.system.videoMemory.empty())
    {
        printf("Memory was not recorded. Only the diagnose profile does.\n");
        return;
    }
    printf("\n== PC ==\n");
    printPc(trace, range);
    std::vector<ProgramMemory> programs = memoryByProgram(trace, range.t0, range.t1);
    std::erase_if(programs, [&](const ProgramMemory& p) { return !wanted(processes, p.process); });
    printf("\n== Memory, by program ==\n");
    if (programs.empty()) printf("  No readings.\n");
    else printf("  %9s %9s %9s %10s %9s %9s | %9s %9s %9s  %s\n", "in memory", "its own", "promised", "change", "most in", "most prom", "video", "most vid", "no fit", "program");
    for (const ProgramMemory& p : std::span(programs).first(std::min(rows, programs.size())))
        printf("  %9s %9s %9s %10s %9s %9s | %9s %9s %9s  %s (%u)\n", amount(p.inRam).c_str(), amount(p.own).c_str(), amount(p.promised).c_str(),
            p.grew ? std::format("{}{}", p.grew > 0 ? '+' : '-', sizeText((uint64_t)std::abs(p.grew))).c_str() : "-", amount(p.mostInRam).c_str(), amount(p.mostPromised).c_str(),
            amount(p.video).c_str(), amount(p.mostVideo).c_str(), amount(p.mostMovedOut).c_str(), printable(trace.processes[p.process].name).c_str(), trace.processes[p.process].pid);
    if (programs.size() > rows) printf("  ... and %zu more programs (-n shows more rows)\n", programs.size() - rows);
}

void printMemoryCosts(const Trace& trace, std::span<const MemoryCost> costs, size_t rows)
{
    printf("\n== Who asked Windows for memory ==\n");
    if (costs.empty())
    {
        printf("  Nobody.\n");
        return;
    }
    printf("  %9s %9s %9s  %s\n", "kept", "asked", "requests", "function: program");
    for (const MemoryCost& cost : costs.first(std::min(rows, costs.size())))
    {
        const std::string function = cost.function.empty() ? "(unknown)" : printable(cost.function);
        printf("  %9s %9s %9u  %s: %s (%u)\n", amount(cost.kept).c_str(), sizeText(cost.bytes).c_str(), cost.requests, function.c_str(), printable(trace.processes[cost.process].name).c_str(), trace.processes[cost.process].pid);
    }
    if (costs.size() > rows) printf("  ... and %zu more functions (-n shows more rows)\n", costs.size() - rows);
    printf("  Kept is what it had not given back at the end. These are the large pieces that a program asks Windows for:\n  the small ones of each object come out of them.\n");
}

void printMemorySummary(const Trace& trace, uint32_t game)
{
    if (trace.system.memory.empty() && trace.system.processMemory.empty()) return;
    printf("\n== Memory and processor ==\n");
    printPc(trace, { trace.start, trace.end });
    for (const ProgramMemory& p : memoryByProgram(trace, trace.start, trace.end))
        if (p.process == game)
            printf("  %s: up to %s in memory%s%s.\n", printable(trace.processes[game].name).c_str(), sizeText(p.mostInRam).c_str(), p.mostVideo ? (" and " + sizeText(p.mostVideo) + " of video memory").c_str() : "",
                p.mostMovedOut ? (", of which " + sizeText(p.mostMovedOut) + " did not fit in the graphics card").c_str() : "");
}

Result<void> writeMemoryCsv(const std::filesystem::path& file, const Trace& trace, TickRange range, std::span<const uint32_t> processes)
{
    std::ofstream out(file, std::ios::binary);
    out << "second,program,pid,in_memory_bytes,own_bytes,promised_bytes\n";
    for (const ProcessMemoryReading& reading : trace.system.processMemory)
    {
        if (reading.time < range.t0 || reading.time >= range.t1 || !wanted(processes, reading.process)) continue;
        const std::string name = quoted(trace.processes[reading.process].name);
        out << std::format("{:.3f},{},{},{},{},{}\n", trace.ms(reading.time - trace.start) / 1000, name, trace.processes[reading.process].pid, reading.inRam, reading.own, reading.promised);
    }
    out.close();
    if (!out) return fail("Could not write " + narrow(file.wstring()));
    return {};
}
}

#include "analysis/report_scope.h"
#include "analysis/pc_use.h"

#include <algorithm>
#include <functional>
#include <map>

namespace kprof
{
namespace
{
constexpr std::string_view kSettings[] = { "os_version", "os_build", "cpu", "cpu_mhz", "logical_cpus", "shared_cores", "core_kinds", "l3_caches", "ram_mb", "gpu", "gpu_driver", "hags", "gpu_other", "game_mode", "vbs", "hvci", "power_plan",
    "timer_resolution_ms", "display", "display_max_hz", "display_other", "capture_profile", "capture_mode", "capture_network", "capture_audio", "capture_pipelines", "capture_priorities", "capture_mmcss", "capture_files", "capture_input", "capture_allocations", "sample_hz", "hardware_counters", "sampled_counter" };

constexpr size_t kTopPrograms = 8;
constexpr double kTopProgramShare = 0.01;       // the least share of the CPU to be one of them
}

std::vector<ProgramShare> programsByName(const Trace& trace, const CpuUsage& usage)
{
    std::map<std::string_view, ProgramShare> byName;
    for (const ProcessUsage& used : usage.processes)
    {
        ProgramShare& program = byName[trace.processes[used.process].name];
        program.process = used.process;
        program.running += used.running;
    }
    std::vector<ProgramShare> programs;
    for (const auto& [name, program] : byName) programs.push_back(program);
    std::ranges::stable_sort(programs, std::greater{}, &ProgramShare::running);
    return programs;
}

std::vector<uint32_t> programsToName(NamedPrograms which, const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings)
{
    std::vector<uint32_t> named;
    if (study.process != kNoIndex) named.push_back(study.process);
    if (which == NamedPrograms::OnlyGame) return named;
    for (const Finding& finding : findings.list) named.append_range(finding.processes);
    size_t top = 0;
    for (const ProgramShare& program : programsByName(trace, usage))
        if (top++ < kTopPrograms && (double)program.running >= kTopProgramShare * (double)usage.capacity) named.push_back(program.process);
    return named;
}

std::vector<SharedSetting> sharedSettings(const Trace& trace, uint32_t process)
{
    const auto all = pcSettings(trace, process);
    std::vector<SharedSetting> settings;
    for (std::string_view key : kSettings)
        for (const auto& [name, value] : all)
            if (name == key) settings.push_back({ key, value });
    return settings;
}
}

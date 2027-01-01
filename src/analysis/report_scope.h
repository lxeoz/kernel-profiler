#pragma once
#include "analysis/findings.h"

#include <string>
#include <string_view>
#include <vector>

// What a report may say about the PC and its programs, the same in all of its formats.
namespace kprof
{
enum class NamedPrograms : uint8_t
{
    Relevant,           // the game, the ones in the findings and the ones that used the CPU most
    OnlyGame,
    All
};

struct ProgramShare
{
    uint32_t process = 0;                   // one of the processes with that name
    int64_t running = 0;                    // the sum of all of them
};
std::vector<ProgramShare> programsByName(const Trace& trace, const CpuUsage& usage);    // the ones that used the CPU most first

// For ReportNamesOptions::programs. With NamedPrograms::All, set ReportNamesOptions::allPrograms too.
std::vector<uint32_t> programsToName(NamedPrograms which, const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings);

// A setting that describes the PC without revealing whose it is. Any other setting of the capture is left out.
struct SharedSetting
{
    std::string_view key;                   // as in pcSettings
    std::string value;
};
// process: as in pcSettings.
std::vector<SharedSetting> sharedSettings(const Trace& trace, uint32_t process);
}

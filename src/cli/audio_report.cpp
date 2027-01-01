#include "cli/audio_report.h"
#include "analysis/audio_use.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <span>

namespace kprof::cli
{
namespace
{
std::string nameOf(const Trace& trace, uint32_t process)
{
    if (process >= trace.processes.size()) return "A program that Windows does not name";
    return printable(trace.processes[process].name) + " (" + std::to_string(trace.processes[process].pid) + ")";
}
}

void printAudioSummary(const Trace& trace, uint32_t game)
{
    printf("\n== Sound ==\n");
    const std::vector<SoundCuts> all = soundCuts(trace, game);
    if (all.empty()) printf("  %s\n", noCutsText(trace).c_str());
    constexpr size_t kPrograms = 4, kTimes = 10;
    for (const SoundCuts& cuts : std::span(all).first(std::min(kPrograms, all.size())))
    {
        if (cuts.kind == AudioGapKind::MixerLate) printf("  Windows, for all the programs: did not mix in time, %s.\n", cutsText(trace, cuts).c_str());
        else printf("  %s: %s, in %.1f s with sound.\n", nameOf(trace, cuts.process).c_str(), cutsText(trace, cuts).c_str(), trace.ms(soundTime(trace, cuts.process)) / 1000);
        for (uint32_t i : std::span(cuts.gaps).first(std::min(kTimes, cuts.gaps.size())))
            printf("    at %.3f s, %s\n", trace.ms(trace.audio.gaps[i].t0 - trace.start) / 1000, cutLengthText(trace, trace.audio.gaps[i]).c_str());
        if (cuts.gaps.size() > kTimes) printf("    ... and %zu more\n", cuts.gaps.size() - kTimes);
    }
    if (all.size() > kPrograms) printf("  ... and %zu more programs\n", all.size() - kPrograms);
}
}

#include "analysis/audio_use.h"
#include "analysis/formatters.h"
#include "analysis/program_choice.h"

#include <algorithm>
#include <format>
#include <tuple>

namespace kprof
{
namespace
{
constexpr double kPauseMs = 1000;           // a longer gap is a pause, not a cut

// The window plays short sounds while it records, to tell the player about it. They say nothing about the PC.
bool isOurs(const Trace& trace, uint32_t process) { return process < trace.processes.size() && programKind(trace.processes[process].name) == ProgramKind::Profiler; }

template <class Wanted> int64_t timeOf(const Trace& trace, Wanted wanted)
{
    // Streams are sorted by start and can overlap: each one adds only the part not covered yet.
    int64_t total = 0, until = trace.start;
    for (const AudioStream& stream : trace.audio.streams)
    {
        if (!wanted(stream)) continue;
        const int64_t t1 = std::min(stream.t1, trace.end);
        total += std::max<int64_t>(0, t1 - std::max(stream.t0, until));
        until = std::max(until, t1);
    }
    return total;
}
}

bool isSoundCut(const Trace& trace, const AudioGap& gap) { return trace.ms(gap.t1 - gap.t0) <= kPauseMs && !isOurs(trace, gap.process); }

std::vector<SoundCuts> soundCuts(const Trace& trace, uint32_t first)
{
    std::vector<SoundCuts> all;
    const std::vector<AudioGap>& gaps = trace.audio.gaps;
    for (uint32_t i = 0; i < gaps.size(); ++i)
    {
        if (!isSoundCut(trace, gaps[i])) continue;
        auto own = std::ranges::find_if(all, [&](const SoundCuts& c) { return c.kind == gaps[i].kind && c.process == gaps[i].process; });
        if (own == all.end()) own = all.insert(all.end(), { .kind = gaps[i].kind, .process = gaps[i].process, .longest = i });
        own->gaps.push_back(i);
        if (gaps[i].t1 - gaps[i].t0 > gaps[own->longest].t1 - gaps[own->longest].t0) own->longest = i;
    }
    std::ranges::stable_sort(all, {}, [&](const SoundCuts& c) {
        const bool program = c.kind == AudioGapKind::ProgramLate;
        return std::tuple(program && c.process == first && first != kNoIndex ? 0 : program ? 2 : 1, -(int64_t)c.gaps.size());
    });
    return all;
}

int64_t soundTime(const Trace& trace) { return timeOf(trace, [&](const AudioStream& s) { return !isOurs(trace, s.process); }); }
int64_t soundTime(const Trace& trace, uint32_t process) { return timeOf(trace, [&](const AudioStream& s) { return s.process == process; }); }

std::string cutLengthText(const Trace& trace, const AudioGap& gap) { return timeText(trace, gap.t1 - gap.t0) + (gap.single ? " or less" : ""); }

std::string cutsText(const Trace& trace, const SoundCuts& cuts)
{
    const std::string length = cutLengthText(trace, trace.audio.gaps[cuts.longest]);
    return cuts.gaps.size() == 1 ? std::format("cut once, for {}", length) : std::format("cut {}, up to {}", countText(cuts.gaps.size(), "time", "times"), length);
}

std::string noCutsText(const Trace& trace)
{
    if (!trace.audio.recorded) return "Whether the sound was cut was not recorded. Only the diagnose profile does.";
    const int64_t time = soundTime(trace);
    if (!time) return "Nothing was playing.";
    return std::format("No cuts in {:.1f} s with sound.", trace.ms(time) / 1000);
}
}

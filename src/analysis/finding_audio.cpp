#include "analysis/finding_rules.h"
#include "analysis/audio_use.h"
#include "analysis/formatters.h"
#include "base/text.h"

#include <algorithm>
#include <format>

// Sound dropouts. They do not slow down the frames, but they are heard.
namespace kprof
{
namespace
{
// When a program stalls, its sound runs out a little later, once the data that it had already delivered has been played.
constexpr int64_t kHeardAfterMs = 60;

size_t withSlowFrames(const FindingInput& in, const SoundCuts& cuts)
{
    const Trace& trace = in.trace;
    const int64_t after = kHeardAfterMs * trace.frequency / 1000;
    return (size_t)std::ranges::count_if(cuts.gaps, [&](uint32_t i) {
        const AudioGap& gap = trace.audio.gaps[i];
        return std::ranges::any_of(in.study.frames().slow, [&](const SlowFrame& s) { return s.window.t0 < gap.t1 && s.window.t1 > gap.t0 - after; });
    });
}

void add(const FindingInput& in, const SoundCuts& cuts, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    const AudioGap& longest = trace.audio.gaps[cuts.longest];
    const bool windows = cuts.kind == AudioGapKind::MixerLate, one = cuts.gaps.size() == 1;
    const bool known = cuts.process < trace.processes.size();
    const bool game = known && equalsNoCase(trace.processes[cuts.process].name, trace.processes[in.study.process].name);
    const std::string times = countText(cuts.gaps.size(), "time", "times"), length = cutLengthText(trace, longest);

    Finding finding{ .kind = FindingKind::AudioDropouts, .confidence = Confidence::Medium };
    if (known && !game) finding.processes.push_back(cuts.process);
    if (windows)
    {
        finding.title = one ? std::string("Windows was late with the sound of all the programs once") : std::format("Windows was late with the sound of all the programs {}", times);
        finding.evidence.push_back(std::format("The speakers had already played all that they had. The part of Windows that mixes the sound (audiodg.exe) had not run for {}{}.", length, one ? "" : " the longest time"));
        finding.doubt = "What is heard is shorter than that, because there is always a little mixed in advance. This does not say what kept Windows from mixing.";
    }
    else
    {
        const std::string whose = game ? "the game" : known ? programName(trace, cuts.process) : "a program";
        finding.title = std::format("The sound of {} was {}", whose, cutsText(trace, cuts));
        finding.evidence.push_back(std::format("Windows went to get more sound and {} had not given it yet. It {}, so it was not simply the end of a sound.", game ? "the game" : "the program",
            one ? "gave more afterwards" : "always gave more afterwards"));
        if (!known) finding.evidence.emplace_back("Windows does not say which program it was.");
        finding.doubt = "A program that leaves its sound empty for a moment on purpose, because it had nothing to play, looks the same.";
    }
    finding.cost = "It does not make the frames slower. It is heard as a crackle or a moment of silence, if something was playing.";
    finding.evidence.push_back(std::format("{} {:.2f} s into the capture.", one ? "It was" : "The longest was", trace.ms(longest.t0 - trace.start) / 1000));
    if (const size_t slow = withSlowFrames(in, cuts))
        finding.evidence.push_back((one ? std::string("It came with a slow frame, or just after one.") : std::format("{} of them came with a slow frame, or just after one.", slow))
            + " That does not prove that one caused the other.");
    const int64_t around = trace.frequency / 5;
    finding.show = { .place = EvidencePlace::Timeline, .t0 = std::max(trace.start, longest.t0 - around), .t1 = std::min(trace.end, longest.t1 + around) };
    out.push_back(std::move(finding));
}
}

void findAudio(const FindingInput& in, std::vector<Finding>& out)
{
    const std::vector<SoundCuts> all = soundCuts(in.trace, in.study.process);
    constexpr size_t kMost = 3;
    for (const SoundCuts& cuts : std::span(all).first(std::min(kMost, all.size()))) add(in, cuts, out);
}
}

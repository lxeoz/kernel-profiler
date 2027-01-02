#include "analysis/finding_rules.h"
#include "analysis/cpu_usage.h"
#include "analysis/diagnosis_text.h"
#include "analysis/known_software.h"
#include "analysis/process_label.h"
#include "analysis/program_choice.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <tuple>

namespace kprof
{
namespace
{
constexpr std::string_view kKeys[] = {
    "shaders", "garbage_collection", "memory_work", "overlay", "security_scan",
    "own_work", "own_thread", "other_program", "background_cpu", "own_threads_cpu", "slow_wakeup", "driver",
    "disk", "paged_memory", "gpu_work", "gpu_shared", "video_memory_wait", "sleep", "missed_refresh", "yielding", "unexplained", "many_causes",
    "slow_group", "marked", "program_event", "not_in_front", "low_memory", "video_memory", "heat", "firmware_limit", "slow_gpu", "shared_core", "cpu_moves", "cpu_full", "other_traffic", "incoming_gap", "audio_dropouts", "graphics_card",
    "gpu_limit", "cpu_limit", "limiter", "vsync", "no_single_limit", "pace_drop", "frame_generation", "uneven_motion", "never_shown", "through_desktop", "refresh_rate",
    "lost_events", "no_threads", "missing_names", "loading_names", "short_capture", "recording_cost", "profiler" };
static_assert(std::size(kKeys) == (size_t)FindingKind::Count);

constexpr FindingRule kGameRules[] = { findUnevenMotion, findPaceDrops, findSlowGroups, findNotInFront, findPace, findPcEvents, findSystemTroubles, findFullCpu, findSharedCore, findCpuMoves, findNetwork, findAudio,
    findGraphicsCard, findRefreshRate, findFrameGeneration, findNeverShown, findDisplayPath };

// The unexplained time and the many small causes put together also hurt, but neither is one cause.
bool isCause(const Finding& finding) { return finding.kind != FindingKind::Unexplained && finding.kind != FindingKind::ManyCauses; }

void addHeadline(const FindingInput& in, Findings& findings)
{
    const GameStudy& study = in.study;
    if (study.process == kNoIndex)
    {
        findings.title = framesRecorded(in.trace) == FramesRecorded::No ? "This capture does not say how a game ran" : "No game to judge";
        findings.summary = study.noGame;
        return;
    }
    const std::string name = in.trace.processes[study.process].name;
    if (!study.hasFrames() || !study.stats.frames)
    {
        findings.title = "Not enough frames to judge";
        findings.summary = std::format("{} hardly drew anything while this was recorded.", name);
        return;
    }
    const std::string measured = std::format("{} of {} in {:.1f} s, {:.0f} FPS on average.", countText(study.stats.frames, "frame", "frames"), name, study.stats.seconds, study.stats.averageFps);
    if (in.series().onDemand)
    {
        findings.title = "This program only draws when something changes";
        findings.summary = measured + " Neither its frames per second nor the time between them say anything about its speed.";
        return;
    }

    // Pauses and uncounted frames are left out of the figures, so they have to be mentioned.
    std::string apart = study.stats.gaps ? std::format(" Apart from that, {} longer than {:.0f} s: loading, a menu or a hidden window, but it can also be a freeze.",
        study.stats.gaps == 1 ? "there was a pause" : std::format("there were {} pauses", study.stats.gaps), FrameBlameOptions{}.pauseMs / 1000) : "";
    if (!study.notCounted.empty()) apart += " " + study.notCounted;
    if (const size_t away = study.stats.away)
        apart += std::format(" {} drawn while another program was in front of the game {} not counted.", countText(away, "frame", "frames"), away == 1 ? "is" : "are");
    const std::vector<SlowFrame>& slow = study.frames().slow;
    const int64_t lost = timeLost(study.frames());
    if (const auto away = std::ranges::find(findings.list, FindingKind::NotInFront, &Finding::kind); away != findings.list.end() && away->frames)
        apart += std::format(" {} of the slow frames came while another program was in front of the game.", away->frames == slow.size() ? "All" : std::to_string(away->frames));
    const std::string slowText = std::format("{} lost {}, {} of the time measured", countText(slow.size(), "slow frame", "slow frames"), timeText(in.trace, lost),
        shareText(in.trace.ms(lost), in.measuredMs()));
    if (const size_t hurt = findings.count(FindingTone::Hurts))
    {
        const std::span<const Finding> costs(findings.list.data(), hurt);      // the list starts with them
        MainCause main = mainCauseOf(costs, study.frames());
        findings.title = std::move(main.text);
        findings.who = std::move(main.who);
        const size_t causes = (size_t)std::ranges::count_if(costs, isCause);
        findings.summary = measured + (slow.empty() ? " None of them stands out as slow, but something takes a part of all of them." : " " + slowText + ".")
            + (!causes ? "" : causes == 1 ? " One cause stands out." : std::format(" {} causes stand out.", causes)) + apart;
        return;
    }
    // Uneven motion costs no time, but it is seen.
    const MotionCheck& motion = study.motion;
    const bool dropped = std::ranges::contains(findings.list, FindingKind::PaceDrop, &Finding::kind);
    findings.title = dropped ? "No slow frames that matter, but the frame rate dropped for a while" : motion.uneven ? "Steady frames, but uneven motion on the screen" : "Nothing important found";
    findings.summary = measured + (slow.empty() ? " " + noSlowFramesText() : " " + slowText + ": too little to notice.")
        + (motion.uneven ? std::format(" But during {:.0f} s many of them were seen too soon or too late.", motion.unevenSeconds) : "")
        + " This only speaks of what happened while recording." + apart;
}
}

std::string_view findingKey(FindingKind kind) { return kind < FindingKind::Count ? kKeys[(size_t)kind] : std::string_view(); }
std::string_view toneKey(FindingTone tone) { return tone == FindingTone::Hurts ? "hurts" : tone == FindingTone::Note ? "note" : "capture"; }

std::string_view confidenceText(Confidence confidence)
{
    return confidence == Confidence::High ? "Well supported" : confidence == Confidence::Medium ? "Likely" : "Only a hint";
}

std::string_view confidenceMeaning(Confidence confidence)
{
    return confidence == Confidence::High ? "What was recorded shows it directly."
        : confidence == Confidence::Medium ? "Most of what was recorded points to it, but part of it is not certain."
        : "It fits with what was recorded, which is not enough to say that it was the reason.";
}

Confidence confidenceOf(uint32_t conclusive, uint32_t frames)
{
    if (!frames || conclusive * 2 < frames) return Confidence::Low;
    return conclusive * 5 >= frames * 4 ? Confidence::High : Confidence::Medium;
}

std::string_view doubtLabel(const Finding& finding)
{
    if (finding.confidence == Confidence::High || finding.kind == FindingKind::Unexplained || finding.kind == FindingKind::NoSingleLimit) return {};
    return confidenceText(finding.confidence);
}

MainCause mainCauseOf(std::span<const Finding> costs, const SequenceBlame& blame)
{
    // With a smaller share, or with another cause close behind, calling it the main one would be a matter of chance.
    constexpr double kLeadShare = 0.25, kLeadOverNext = 1.5, kMost = 0.5;
    const int64_t lost = timeLost(blame);
    const double unexplained = lost > 0 ? (double)blame.unexplained / (double)lost : 0;
    const auto ofTime = [](double share) { return shareText(share, 1) + " of the time lost"; };

    const auto first = std::ranges::find_if(costs, isCause);
    if (std::ranges::contains(costs, FindingKind::Unexplained, &Finding::kind)) return { .text = "Mostly unexplained: " + ofTime(unexplained) };
    if (first == costs.end()) return { .text = "No single main cause: many small ones add up" };
    if (first->share > 0 && unexplained >= first->share) return { .text = std::format("No clear main cause: {} is not explained", ofTime(unexplained)) };

    const Finding& top = *first;
    const bool leads = first == costs.begin() && !std::ranges::contains(costs, FindingKind::ManyCauses, &Finding::kind)
        && (costs.size() == 1 || top.harm >= kLeadOverNext * costs[1].harm) && (top.share <= 0 || top.share >= kLeadShare);
    std::string doubt(doubtLabel(top));
    if (!doubt.empty()) doubt = " (" + lowerCase(doubt) + ")";
    // If it made no frame slow, what it takes from every frame is its whole cost.
    const std::string cost = top.share > 0 ? ofTime(top.share) : top.everyFrame + " of every frame";
    return { .text = leads ? std::format("{} {}: {}{}", top.share <= 0 || top.share > kMost ? "Mostly" : "Mainly", top.name, cost, doubt)
            : std::format("No single main cause: the largest, {}, took {}{}", top.name, cost, doubt), .who = top.who, .finding = &top };
}

std::string withShortName(std::string_view title, std::string_view who)
{
    constexpr size_t kLongest = 30, kTail = 10;     // in characters, which can take several bytes
    const auto starts = [](char c) { return ((unsigned char)c & 0xC0) != 0x80; };
    std::string out(title);
    const size_t at = who.empty() ? std::string::npos : title.find(who);
    const size_t letters = (size_t)std::ranges::count_if(who, starts);
    if (at == std::string::npos || letters <= kLongest) return out;
    // Where a character starts, so that none is cut in half.
    const auto byteOf = [&](size_t letter) { size_t i = 0; for (; i < who.size(); ++i) if (starts(who[i]) && !letter--) break; return i; };
    return out.replace(at, who.size(), std::format("{}…{}", who.substr(0, byteOf(kLongest - kTail - 1)), who.substr(byteOf(letters - kTail))));
}

std::string FindingInput::settingOr(std::string_view key, std::string_view other) const
{
    const std::string* value = trace.setting(key);
    return value ? *value : std::string(other);
}

std::string programName(const Trace& trace, uint32_t process)
{
    if (process >= trace.processes.size()) return "an unknown program";
    const Process& p = trace.processes[process];
    const Known* known = knownProcess(p.name);
    return known ? withLabel(p.name, known) : processLabel(p);
}

bool isWindowsItself(const Trace& trace, uint32_t process)
{
    if (process >= trace.processes.size()) return true;
    const Process& p = trace.processes[process];
    if (p.pid == kIdlePid || p.pid == kSystemProcess) return true;
    constexpr std::string_view kCore[] = { "csrss.exe", "dwm.exe", "smss.exe", "wininit.exe", "services.exe", "lsass.exe", "svchost.exe", "audiodg.exe", "registry", "memcompression", "memory compression", "secure system" };
    return std::ranges::any_of(kCore, [&](std::string_view name) { return equalsNoCase(p.name, name); });
}

size_t Findings::count(FindingTone tone) const { return (size_t)std::ranges::count(list, tone, &Finding::tone); }

std::vector<Finding> whatCostTime(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop)
{
    std::vector<Finding> costs;
    const FindingInput input{ trace, usage, study, namer, stop };
    if (!study.hasFrames() || !study.stats.frames || input.series().onDemand || stop.stop_requested()) return costs;
    findCauses(input, costs);
    std::ranges::stable_sort(costs, std::greater{}, &Finding::harm);
    return costs;
}

Findings findWhatStandsOut(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop)
{
    Findings findings;
    const FindingInput input{ trace, usage, study, namer, stop };
    findings.list = whatCostTime(trace, usage, study, namer, stop);
    findCaptureLimits(input, findings.list);
    if (study.hasFrames() && study.stats.frames && !input.series().onDemand)
        for (FindingRule rule : kGameRules)
        {
            if (stop.stop_requested()) return findings;
            rule(input, findings.list);
        }
    // What limits the capture goes before the notes, because they depend on it.
    auto rank = [](const Finding& f) { return std::tuple(f.tone == FindingTone::Hurts ? 0 : f.tone == FindingTone::Capture ? 1 : 2, -f.harm); };
    std::ranges::stable_sort(findings.list, {}, rank);
    addHeadline(input, findings);
    return findings;
}
}

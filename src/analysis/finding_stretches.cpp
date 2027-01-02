#include "analysis/finding_rules.h"
#include "analysis/formatters.h"
#include "analysis/network_use.h"
#include "analysis/pace_drops.h"
#include "analysis/process_label.h"
#include "analysis/program_events.h"
#include "analysis/rate_test.h"
#include "analysis/slow_groups.h"
#include "analysis/system_notes.h"
#include "analysis/window_focus.h"

#include <algorithm>
#include <format>
#include <map>

// Findings about a part of the capture: slow frames that came together, and stretches with a lower frame rate.
namespace kprof
{
namespace
{
std::string secondText(const Trace& trace, int64_t time) { return std::format("{:.1f} s", trace.ms(time - trace.start) / 1000); }
std::string lengthText(const Trace& trace, int64_t ticks) { return std::format("{:.1f} s", trace.ms(ticks) / 1000); }
std::string fromTo(const Trace& trace, int64_t t0, int64_t t1) { return std::format("from {} to {}", secondText(trace, t0), secondText(trace, t1)); }
double fpsOf(double frameMs) { return 1000 / std::max(frameMs, 0.001); }

// What most of them were due to, if they share it. costs: the findings that hurt.
void addSharedCause(const FindingInput& in, const SlowGroup& group, std::span<const Finding> costs, Finding& finding)
{
    constexpr double kMost = 0.6;
    const std::span slow = std::span(in.study.frames().slow).subspan(group.first, group.count);
    const Finding* shared = nullptr;
    size_t most = 0;
    for (const Finding& cost : costs)
    {
        if (cost.tone != FindingTone::Hurts || cost.slowFrames.empty() || cost.kind == FindingKind::Unexplained || cost.kind == FindingKind::ManyCauses) continue;
        const auto led = (size_t)std::ranges::count_if(slow, [&](const SlowFrame& frame) {
            return frame.category != CauseCategory::Unknown && std::ranges::contains(cost.causes, idOf(frame.causes[0]));
        });
        if (led > most) most = led, shared = &cost;
    }
    if (!shared || (double)most < kMost * (double)group.count) return;
    finding.evidence.push_back(std::format("The main cause of {} was the same: {}.", most == group.count ? "all of them" : std::format("{} of them", most), shared->name));
    finding.processes = shared->processes;
}

// What else was going on, only if it is not as common in the rest of the capture. None of it is said to be the reason.
void addCompany(const FindingInput& in, const SlowGroup& group, Finding& finding)
{
    constexpr double kChance = 0.1, kBeforeMs = 500, kPassing = 0.5;
    constexpr size_t kMostTold = 3;
    const Trace& trace = in.trace;
    const int64_t t0 = group.t0 - (int64_t)(kBeforeMs / 1000 * (double)trace.frequency), t1 = group.t1;
    const double whole = (double)(trace.end - trace.start);

    std::vector<const PcEvent*> here;
    const std::vector<PcEvent> events = pcEvents(trace, nullptr);
    size_t programs = 0;
    for (const PcEvent& event : events)
    {
        if (event.kind == PcEventKind::Marked || event.process == in.study.process) continue;
        ++programs;
        if (event.time >= t0 && event.time <= t1) here.push_back(&event);
    }
    if (!here.empty() && chanceOfAtLeast((double)here.size(), (double)programs, std::min(1.0, (double)(t1 - t0) / whole)) < kChance)
    {
        std::string text;
        for (size_t i = 0; i < std::min(here.size(), kMostTold); ++i)
        {
            text += (i ? "; " : "") + pcEventText(trace, *here[i]);
            if (!std::ranges::contains(finding.processes, here[i]->process)) finding.processes.push_back(here[i]->process);
        }
        if (here.size() > kMostTold) text += std::format("; and {} more", here.size() - kMostTold);
        finding.evidence.push_back(std::format("At the same time: {}.", text));
    }

    if (trace.network.recorded)
        for (const NetworkGap& gap : incomingPace(trace, in.study.process).gaps)
            if (gap.t0 <= t1 && gap.t1 >= t0)
            {
                finding.evidence.push_back(std::format("At the same time, nothing from the network reached the game for {}.", timeText(trace, gap.t1 - gap.t0)));
                break;
            }

    std::map<SystemTrouble, std::pair<int64_t, bool>> troubles;     // how long in all, and whether also here
    for (const TroubleSpan& span : troubleSpans(trace, in.study.process))
    {
        auto& [length, now] = troubles[span.trouble];
        length += std::max<int64_t>(0, std::min(span.t1, trace.end) - std::max(span.t0, trace.start));
        now |= span.t0 <= group.t1 && span.t1 >= group.t0;
    }
    for (const auto& [trouble, seen] : troubles)
    {
        if (!seen.second || (double)seen.first > kPassing * whole) continue;       // what lasts is not special of this moment
        const std::string_view what = trouble == SystemTrouble::Memory ? "the PC was almost out of memory" : trouble == SystemTrouble::VideoMemory ? "the game did not fit in the memory of the graphics card"
            : trouble == SystemTrouble::Heat ? "the processor was being slowed down to cool it" : trouble == SystemTrouble::Firmware ? "the PC was holding the processor back"
            : "the graphics card was going slower than usual";
        finding.evidence.push_back(std::format("At the same time, {}.", what));
    }
}

std::string limitSubject(FrameLimit limit) { return limit == FrameLimit::Gpu ? "the graphics card" : limit == FrameLimit::Cpu ? "the processor" : limit == FrameLimit::Limiter ? "an FPS limit" : "the refresh of the screen"; }

// What was different in a drop, with the figures that say what sets the pace. Empty if they do not tell.
std::string whatChanged(const FrameStats& here, const FrameStats& whole)
{
    constexpr double kMore = 1.2;
    const auto known = [](const FrameStats& stats) { return stats.limit.limit != FrameLimit::Unclear; };
    if (!known(here)) return {};
    const auto grew = [&](const Spread& now, const Spread& usual) { return now.count && usual.count && now.median >= kMore * usual.median && now.median - usual.median >= 0.1; };
    std::string text = std::format("{} set the pace then", limitSubject(here.limit.limit));
    if (known(whole)) text += here.limit.limit == whole.limit.limit ? ", as in the capture as a whole" : std::format(", and in the capture as a whole it was {}", limitSubject(whole.limit.limit));
    text += ".";
    if (here.limit.limit != FrameLimit::Cpu && grew(here.gpu, whole.gpu) && !here.gpuAtMost)
        text += std::format(" The work of the graphics card for each frame went from the usual {:.1f} ms to {:.1f} ms.", whole.gpu.median, here.gpu.median);
    else if (here.limit.limit == FrameLimit::Cpu && grew(here.cpu, whole.cpu))
        text += std::format(" The thread that presents the frames went from the usual {:.1f} ms of work in each one to {:.1f} ms.", whole.cpu.median, here.cpu.median);
    return text;
}
}

void findSlowGroups(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    const SequenceBlame& blame = in.study.frames();
    // Slow frames that come back at a regular pace are told as that.
    if (blame.period.period || in.series().onDemand) return;
    const int64_t lost = timeLost(blame);
    std::vector<Finding> found;
    const auto drop = std::ranges::find(out, FindingKind::PaceDrop, &Finding::kind);
    for (const SlowGroup& group : findSlowGroups(trace, blame))
    {
        // The stretch where the frame rate was low has already been told.
        if (drop != out.end() && (std::min(group.t1, drop->show.t1) - std::max(group.t0, drop->show.t0)) * 2 > group.t1 - group.t0) continue;
        int64_t here = 0;
        const SlowFrame* worst = nullptr;
        for (size_t i = group.first; i < group.first + group.count; ++i)
        {
            here += std::max<int64_t>(blame.slow[i].excess, 0);
            if (!worst || blame.slow[i].excess > worst->excess) worst = &blame.slow[i];
        }
        Finding finding{ .kind = FindingKind::SlowGroup, .frames = (uint32_t)group.count,
            .show = { .place = EvidencePlace::Timeline, .process = in.study.process, .t0 = group.t0, .t1 = group.t1 } };
        finding.title = group.count == blame.slow.size() ? std::format("All the {} slow frames came within {}", group.count, lengthText(trace, group.t1 - group.t0))
            : std::format("{} of the {} slow frames came within {}", group.count, blame.slow.size(), lengthText(trace, group.t1 - group.t0));
        finding.cost = std::format("It was {} of the capture. They lost {}, {} of all that was lost to slow frames.", fromTo(trace, group.t0, group.t1), timeText(trace, here), shareText((double)here, (double)lost));
        finding.evidence.push_back(group.expected < 0.95 ? std::string("If they had been spread over the whole capture, a stretch that long would usually have one or none.")
            : std::format("If they had been spread over the whole capture, a stretch that long would have about {:.0f}.", group.expected));
        finding.evidence.push_back(std::format("The worst of them took {} instead of {}, at {:.2f} s.", timeText(trace, worst->window.t1 - worst->window.t0), timeText(trace, worst->typical),
            trace.ms(worst->window.t0 - trace.start) / 1000));
        addSharedCause(in, group, out, finding);
        addCompany(in, group, finding);
        found.push_back(std::move(finding));
    }
    out.append_range(std::move(found));
}

void findPaceDrops(const FindingInput& in, std::vector<Finding>& out)
{
    constexpr size_t kMostTold = 4;
    if (in.series().onDemand) return;           // it has no rate to keep
    const Trace& trace = in.trace;
    const auto [usualMs, drops] = findPaceDrops(trace, in.series(), in.stats());
    if (drops.empty()) return;
    const auto severity = [](const PaceDrop& drop) { return drop.frameMs * (double)(drop.t1 - drop.t0); };
    const PaceDrop& worst = *std::ranges::max_element(drops, {}, severity);
    const double usual = fpsOf(usualMs);
    Finding finding{ .kind = FindingKind::PaceDrop, .show = { .place = EvidencePlace::Timeline, .process = in.study.process, .t0 = worst.t0, .t1 = worst.t1 } };
    const std::string lowest = std::format("about {:.0f} FPS for {}", fpsOf(worst.frameMs), lengthText(trace, worst.t1 - worst.t0));
    int64_t length = 0;
    size_t slow = 0, frames = 0;
    for (const PaceDrop& drop : drops) length += drop.t1 - drop.t0, slow += drop.stats.stutters, frames += drop.stats.frames;
    if (drops.size() == 1)
    {
        finding.title = std::format("The frame rate dropped to {}, from {:.0f}", lowest, usual);
        finding.cost = std::format("It was {} of the capture.", fromTo(trace, worst.t0, worst.t1));
    }
    else
    {
        finding.title = std::format("The frame rate dropped {} times and stayed low for a while, once to {}, from {:.0f}", drops.size(), lowest, usual);
        finding.cost = std::format("It was low for {} in all, {} of the time measured.", lengthText(trace, length), shareText(trace.ms(length), in.measuredMs()));
        for (size_t i = 0; i < std::min(drops.size(), kMostTold); ++i)
            finding.evidence.push_back(std::format("From {} to {} it was at about {:.0f} FPS.", secondText(trace, drops[i].t0), secondText(trace, drops[i].t1), fpsOf(drops[i].frameMs)));
        if (drops.size() > kMostTold) finding.evidence.push_back(std::format("And {} more.", drops.size() - kMostTold));
    }
    // The slow frames are only those that take longer than their neighbours, so the time lost to them does not count this.
    if (!slow) finding.cost += " None of those frames counts as slow, because each one is only compared with its neighbours.";
    else if (slow * 2 < frames) finding.cost += " Most of those frames do not count as slow, because each one is only compared with its neighbours.";
    if (std::string changed = whatChanged(worst.stats, in.stats()); !changed.empty())
    {
        if (drops.size() > 1) changed = "In the worst one, " + changed;
        else changed[0] = (char)(changed[0] - 'a' + 'A');
        finding.evidence.push_back(std::move(changed));
    }
    constexpr double kMost = 0.5;
    if (awayShare(awaySpans(trace, in.study.process), worst.t0, worst.t1) >= kMost) finding.evidence.emplace_back("Another program was in front of the game then, and many games slow down on purpose meanwhile.");
    else finding.doubt = "It may just be a heavier scene, or another part of the game: the capture does not say what was on the screen.";
    out.push_back(std::move(finding));
}

void findNotInFront(const FindingInput& in, std::vector<Finding>& out)
{
    constexpr size_t kMostTold = 4;
    const Trace& trace = in.trace;
    if (in.series().onDemand) return;
    const std::vector<AwaySpan> spans = awaySpans(trace, in.study.process);
    if (spans.empty()) return;
    const std::vector<SlowFrame>& slow = in.study.frames().slow;
    uint32_t count = 0;
    int64_t lost = 0, length = 0;
    for (const AwaySpan& span : spans) length += span.t1 - span.t0;
    for (const SlowFrame& frame : slow)
        if (awayShare(spans, frame.window.t0, frame.window.t1) > 0) ++count, lost += std::max<int64_t>(frame.excess, 0);
    // Those that were left out. None if the game was behind for most of the capture.
    size_t apart = 0;
    int64_t apartTime = 0, longestApart = 0;
    for (const FrameWindow& frame : in.study.frames().sequence.frames)
        if (frame.verdict == FrameVerdict::Away) ++apart, apartTime += frame.t1 - frame.t0, longestApart = std::max(longestApart, frame.t1 - frame.t0);
    const auto drop = std::ranges::find(out, FindingKind::PaceDrop, &Finding::kind);
    if (!apart && !count && (drop == out.end() || awayShare(spans, drop->show.t0, drop->show.t1) <= 0)) return;      // it did no harm
    const AwaySpan& longest = *std::ranges::max_element(spans, {}, [](const AwaySpan& span) { return span.t1 - span.t0; });
    Finding finding{ .kind = FindingKind::NotInFront, .frames = count, .show = { .place = EvidencePlace::Timeline, .process = in.study.process, .t0 = longest.t0, .t1 = longest.t1 } };
    finding.title = spans.size() == 1 ? std::format("Another program was in front of the game for {}", lengthText(trace, length))
        : std::format("Other programs were in front of the game {} times, {} in all", spans.size(), lengthText(trace, length));
    finding.cost = apart ? std::format("{} drawn then, {:.0f} FPS on average, and the longest took {}. They are not in the figures or among the slow frames.",
            apart == 1 ? "1 frame was" : countText(apart) + " frames were", fpsOf(trace.ms(apartTime) / (double)apart), timeText(trace, longestApart))
        : count ? std::format("{} of the {} came then, and lost {}.", count, countText(slow.size(), "slow frame", "slow frames"), timeText(trace, lost)) : "No slow frame came then, but the frame rate was lower.";
    for (const AwaySpan& span : std::span(spans).first(std::min(spans.size(), kMostTold)))
    {
        const std::string who = span.other == kNoIndex ? "no program" : processLabel(trace.processes[span.other]);
        finding.evidence.push_back(std::format("From {} to {} it was {}.", secondText(trace, span.t0), secondText(trace, span.t1), who));
        if (span.other != kNoIndex && !std::ranges::contains(finding.processes, span.other)) finding.processes.push_back(span.other);
    }
    if (spans.size() > kMostTold) finding.evidence.push_back(std::format("And {} more.", spans.size() - kMostTold));
    finding.evidence.emplace_back("Many games slow down on purpose while they are not in front, so these frames say little about how the game runs when it is played.");
    if (!apart) finding.evidence.emplace_back("It was like that for most of the time, so these frames are judged like the others.");
    out.push_back(std::move(finding));
}
}

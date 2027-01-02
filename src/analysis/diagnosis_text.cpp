#include "analysis/diagnosis_text.h"
#include "analysis/cause_evidence.h"
#include "analysis/culprit_names.h"
#include "analysis/function_costs.h"
#include "analysis/known_software.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <map>

namespace kprof
{
namespace
{
constexpr double kShortCaptureSeconds = 10;
constexpr double kWorthNaming = 0.1;        // a thread with a smaller part of a cause is not named
constexpr size_t kNamedThreads = 3;

std::string joined(const std::vector<std::string>& items)
{
    std::string text;
    for (const auto& item : items) text += (text.empty() ? "" : ", ") + item;
    return text;
}
}

std::string_view causeKey(CauseCategory category)
{
    switch (category)
    {
    case CauseCategory::OwnCpu:         return "cpu";
    case CauseCategory::Preempted:      return "preempted";
    case CauseCategory::SchedulerDelay: return "scheduler";
    case CauseCategory::Interrupt:      return "interrupt";
    case CauseCategory::OtherThread:    return "lock";
    case CauseCategory::Disk:           return "disk";
    case CauseCategory::HardFault:      return "fault";
    case CauseCategory::Gpu:            return "gpu";
    case CauseCategory::DeliberateWait: return "wait";
    case CauseCategory::Unknown:        break;
    }
    return "unknown";
}

std::string_view causeTitle(CauseCategory category, SegmentKind what)
{
    if (what == SegmentKind::VideoMemory) return "Waiting for video memory";
    switch (category)
    {
    case CauseCategory::OwnCpu:         return "Its own CPU work";
    case CauseCategory::Preempted:      return "Another program had the CPU";
    case CauseCategory::SchedulerDelay: return "A free CPU was slow to wake up";
    case CauseCategory::Interrupt:      return "Interrupted by a driver";
    case CauseCategory::OtherThread:    return "Waiting for another thread";
    case CauseCategory::Disk:           return "Disk";
    case CauseCategory::HardFault:      return "Memory read from the disk";
    case CauseCategory::Gpu:            return "GPU";
    case CauseCategory::DeliberateWait: return "Waiting on purpose";
    case CauseCategory::Unknown:        break;
    }
    return "Unexplained";
}

std::string culpritText(const Trace& trace, uint32_t process, uint32_t thread, Frame routine, CauseCategory category, FrameNamer& namer)
{
    if (category == CauseCategory::Interrupt) return namer.name(routine);
    std::string text;
    if (process == kNoIndex) process = trace.processOf(thread);
    if (process < trace.processes.size())
        text = processLabelWithPid(trace.processes[process]);
    if (thread < trace.threads.size() && trace.threads[thread].tid)
    {
        const Thread& t = trace.threads[thread];
        text += std::format("{}thread {}", text.empty() ? "" : ", ", t.name.empty() ? threadLabel(trace, thread) : std::format("{} {}", t.tid, t.name));
    }
    return text;
}

std::string_view activityText(CauseCategory category, SegmentKind what)
{
    if (category == CauseCategory::DeliberateWait)
        return what == SegmentKind::Vsync ? "waiting for the screen refresh" : what == SegmentKind::Ready ? "waiting in a loop" : "sleeping on a timer";
    if (what == SegmentKind::FileCall) return "waiting for a file, not for the disk";
    if (what == SegmentKind::VideoMemory) return "waiting for video memory to be ready";
    if (category != CauseCategory::OtherThread) return "";
    if (what == SegmentKind::Ready) return "which was waiting in a loop";
    return what == SegmentKind::Timer ? "which was sleeping" : what == SegmentKind::Running ? "which was still working" : "";
}

std::string hottestFunction(const Trace& trace, const SlowFrame& slow, const FrameCause& cause, FrameNamer& namer)
{
    auto samples = causeSamples(trace, slow, cause);
    if (samples.empty()) return {};
    auto top = topBySelf(functionCosts(trace, samples, namer), 1);
    return top.empty() || !top[0].self ? std::string() : top[0].name;
}

std::string doubtsText(uint8_t doubts)
{
    std::vector<std::string> reasons;
    if (doubts & kLostEvents) reasons.emplace_back("part of the recording is missing");
    if (doubts & kUnexplained) reasons.emplace_back("too much is left unexplained");
    if (doubts & kFewReferences) reasons.emplace_back("there are few normal frames around it");
    if (doubts & kNotSeen) reasons.emplace_back("the screen did not show this delay");
    if (doubts & kFewSamples) reasons.emplace_back("something may have stopped the CPU");
    return joined(reasons);
}

std::string_view causeShortTitle(CauseCategory category, SegmentKind what)
{
    switch (category)
    {
    case CauseCategory::OwnCpu:         return "Own CPU work";
    case CauseCategory::Preempted:      return "Lost the CPU";
    case CauseCategory::SchedulerDelay: return "CPU slow to wake";
    case CauseCategory::Interrupt:      return "Driver";
    case CauseCategory::OtherThread:    return "Waited for another thread";
    case CauseCategory::Disk:           return what == SegmentKind::FileCall ? "Slow file" : "Disk";
    case CauseCategory::HardFault:      return "Memory from disk";
    case CauseCategory::Gpu:            return what == SegmentKind::VideoMemory ? "Video memory" : "GPU";
    case CauseCategory::DeliberateWait: return what == SegmentKind::Vsync ? "Screen refresh" : what == SegmentKind::Ready ? "Waiting in a loop" : "Sleep";
    case CauseCategory::Unknown:        break;
    }
    return "Unexplained";
}

Presenter presenterOf(const Trace& trace, const SlowFrame& slow)
{
    const GameFrame& frame = trace.graphics.frames[slow.window.frame];
    return { frame.process, frame.thread };
}

std::string_view causeTitle(const FrameCause& cause, Presenter presenter)
{
    if (cause.category == CauseCategory::Preempted && cause.process == presenter.process) return "Another of its threads had the CPU";
    if (cause.category == CauseCategory::DeliberateWait)
        return cause.what == SegmentKind::Vsync ? "Waiting for the screen refresh" : cause.what == SegmentKind::Ready ? "Waiting in a loop" : "Sleeping on a timer";
    if (cause.what == SegmentKind::FileCall) return "A file that took its time";
    return causeTitle(cause.category, cause.what);
}

std::string_view causeMeaning(const FrameCause& cause, Presenter presenter, bool several)
{
    const bool own = cause.process == presenter.process;
    switch (cause.category)
    {
    case CauseCategory::OwnCpu:
        return "The thread that hands over the frames had more to do than usual, or needed longer for the same.";
    case CauseCategory::Preempted:
        return own ? "The game was ready to work, but another of its own threads was using its CPU." : "The game was ready to work, but something else was using its CPU.";
    case CauseCategory::SchedulerDelay:
        return "The game was ready to work and its CPU had nothing else to do, but it took a moment to start, as when it is asleep to save power.";
    case CauseCategory::Interrupt:
        return "Windows stops whatever a CPU is doing when a device asks for attention, and the game had to wait until its driver was done.";
    case CauseCategory::OtherThread:
        if (cause.what == SegmentKind::Timer)
            return several ? "The frame could not be finished until these threads were done, and they were asleep." : "The frame could not be finished until this thread was done, and it was asleep.";
        if (cause.what == SegmentKind::Ready)
            return several ? "The frame could not be finished until these threads were done, and they were waiting for something too, asking again and again."
                : "The frame could not be finished until this thread was done, and it was waiting for something too, asking again and again.";
        if (own && several) return "The frame could not be finished until these threads were done. They did not take the CPU from anybody: they are what the game was waiting for.";
        return own || cause.process == kNoIndex ? "The frame could not be finished until this thread was done. It did not take the CPU from anybody: it is what the game was waiting for."
            : "The frame could not be finished until this program had done something for the game. It did not take the CPU from anybody: it is what the game was waiting for.";
    case CauseCategory::Disk:
        return cause.what == SegmentKind::FileCall ? "The game asked Windows for something about a file, and the answer took long although no disk was busy with it."
            : "The game could not go on until the disk had finished.";
    case CauseCategory::HardFault:
        return "The game used something that was not in RAM at that moment, and had to stop until it was read from the disk.";
    case CauseCategory::Gpu:
        if (cause.what == SegmentKind::VideoMemory) return "The game could not go on until Windows had memory of the graphics card ready for it.";
        return own ? "The game could not go on until the graphics card had finished the work that it had sent." : "The game had to wait while the graphics card worked for another program.";
    case CauseCategory::DeliberateWait:
        return cause.what == SegmentKind::Vsync ? "The work was done, and the game was only waiting for the screen to refresh."
            : cause.what == SegmentKind::Ready ? "The game was asking again and again if something was ready. It was waiting, not working."
            : "The game itself had asked to sleep, as an FPS limiter does, and woke up later than usual.";
    case CauseCategory::Unknown:
        break;
    }
    return "This time was lost, but the capture does not say what the game was waiting for. Nobody is blamed for it.";
}

std::string causeLabel(CauseCategory category, std::string_view title, std::string_view who)
{
    if (who.empty()) return std::string(title);
    const std::string_view verb = category == CauseCategory::OtherThread ? "Waited for" : category == CauseCategory::Preempted ? "Lost the CPU to" : category == CauseCategory::Interrupt ? "Interrupted by" : "";
    return verb.empty() ? std::format("{}: {}", title, who) : std::format("{} {}", verb, who);
}

std::string_view noCauseTitle(const SlowFrame& slow) { return isMostlyUnexplained(slow) ? "Unexplained" : "Several causes"; }

ThreadSplit splitByThread(const Trace& trace, std::span<const ThreadShare> threads)
{
    ThreadSplit split;
    double all = 0;
    for (const ThreadShare& share : threads) all += (double)share.ticks;
    if (all <= 0) return split;
    std::vector<std::pair<std::string, double>> names;
    for (const ThreadShare& share : threads)
    {
        const std::string name = !isKnownThread(trace, share.thread) ? "an unknown thread" : (trace.threads[share.thread].name.empty() ? "thread " : "") + threadLabel(trace, share.thread);
        auto same = std::ranges::find(names, name, &std::pair<std::string, double>::first);
        if (same == names.end()) same = names.insert(names.end(), { name, 0 });
        same->second += (double)share.ticks / all;
    }
    std::ranges::stable_sort(names, std::greater{}, &std::pair<std::string, double>::second);
    split.several = (double)threads[0].ticks < (1 - kWorthNaming) * all;
    split.mostly = names[0].second > 0.5;
    split.top = names[0].first;
    if (!split.several || names.size() == 1) return split;
    int left = 100;
    for (size_t i = 0; i < names.size(); ++i)
    {
        // The last one is named however small it is, because "others" would say less in the same space.
        const bool last = i + 1 == names.size();
        if (i && (i == kNamedThreads || (names[i].second < kWorthNaming && !last))) { split.text += std::format(", others {}%", left); break; }
        const int percent = last ? left : std::min(left, (int)(100 * names[i].second + 0.5));
        split.text += std::format("{}{} {}%", i ? ", " : "", names[i].first, percent);
        left -= percent;
    }
    return split;
}

std::string threadSplitText(const Trace& trace, const FrameCause& cause)
{
    return cause.category == CauseCategory::OtherThread || cause.category == CauseCategory::Preempted ? splitByThread(trace, cause.threads).text : std::string();
}

std::string threadsText(const Trace& trace, uint32_t home, uint32_t process, const ThreadSplit& split)
{
    const std::string whose = process == home ? "other threads of its own" : "threads of " + otherProcess(trace, home, process);
    if (split.text.empty()) return std::format("{}, all of them {}", whose, split.top);
    return split.mostly ? std::format("{}, mostly {}", whose, split.top) : std::format("{} ({})", whose, split.text);
}

std::string unknownReasonText(const Trace& trace, const ChainSegment& segment)
{
    switch (segment.reason)
    {
    case UnknownReason::None:           return {};
    case UnknownReason::NoRuns:         return trace.schedule.runs.empty() ? "what the threads were doing was not recorded" : "the thread did not run again before the recording ended";
    case UnknownReason::MissingWake:    return "what ended the wait was not recorded";
    case UnknownReason::LostSwitch:     return "how the thread stopped was not recorded";
    case UnknownReason::Contradictory:  return "what was recorded about that moment contradicts itself";
    case UnknownReason::Cycle:          return "following who woke whom leads back to a thread that was already waiting";
    case UnknownReason::TooDeep:        return "too many threads were waiting one for another to follow them all";
    case UnknownReason::NoOccupant:     return "the thread was ready to run, but what its CPU was doing was not recorded";
    case UnknownReason::NotSubmitted:   return "the wait had begun before the disk or the graphics card was asked for anything";
    case UnknownReason::NoGpuData:      return "what the graphics card was doing at that moment was not recorded";
    case UnknownReason::UnknownSignal:  break;
    }
    // Who ended the wait is known only if the interrupt was recorded, and it is often a driver of Windows or its kernel.
    if (segment.interrupt >= trace.interrupts.size()) return "the wait was ended from inside Windows or from a driver, and which of them was not recorded";
    const uint32_t module = frameModule(trace.interrupts[segment.interrupt].routine);
    if (module >= trace.modules.size()) return "a driver that could not be identified ended the wait, which does not say what it was for";
    if (isKernel(trace.modules[module])) return "Windows itself ended the wait, which does not say what it was for";
    const std::string name = narrow(fileNameOf(trace.modules[module].path));
    return std::format("the driver {} ended the wait, which does not say what it was for", withLabel(name, knownModule(name)));
}

std::string unexplainedReason(const Trace& trace, std::span<const SlowFrame> frames)
{
    std::map<std::string, double> reasons;
    double all = 0;
    for (const SlowFrame& slow : frames)
    {
        // Each frame counts by what it lost, and the pieces of a frame by their length.
        const double lost = (double)lostTo(slow, slow.unexplained);
        double length = 0;
        for (uint32_t i : slow.unexplained.segments) length += (double)(slow.chain.segments[i].t1 - slow.chain.segments[i].t0);
        if (lost <= 0 || length <= 0) continue;
        for (uint32_t i : slow.unexplained.segments)
        {
            const ChainSegment& segment = slow.chain.segments[i];
            reasons[unknownReasonText(trace, segment)] += lost * (double)(segment.t1 - segment.t0) / length;
        }
        all += lost;
    }
    if (reasons.empty()) return {};
    constexpr double kNearlyAll = 0.95;
    const auto& [why, ticks] = *std::ranges::max_element(reasons, {}, [](const auto& entry) { return entry.second; });
    if (ticks >= kNearlyAll * all) return std::format("The reason: {}.", why);
    return std::format("The main reason, for {} of it: {}.", shareText(ticks, all), why);
}

std::string causePhrase(const Trace& trace, Presenter presenter, const FrameCause& cause, FrameNamer& namer, std::string_view files)
{
    const std::string inFiles = files.empty() ? "" : std::format(" ({})", files);
    const uint32_t home = presenter.process;
    const bool known = isKnownThread(trace, cause.thread);
    const ThreadSplit split = splitByThread(trace, cause.threads);
    const bool several = split.several;
    auto who = [&]() -> std::string {
        if (!known) return cause.process == kNoIndex ? "an unknown thread" : otherProcess(trace, home, cause.process);
        return several ? threadsText(trace, home, trace.processOf(cause.thread), split) : threadObject(trace, home, cause.thread);
    };
    switch (cause.category)
    {
    case CauseCategory::OwnCpu:         return (known ? "more time on the CPU in " + threadObject(trace, home, cause.thread) : std::string("more time on the CPU of its own")) + ", working or waiting in a loop";
    case CauseCategory::Preempted:      return "losing the CPU to " + who();
    case CauseCategory::SchedulerDelay: return "waiting for a CPU that was free but slow to wake up";
    case CauseCategory::Interrupt:
    {
        const std::string& name = namer.name(cause.routine);
        const std::string driver = driverTitle(name);
        return "interrupts of " + (driver.empty() ? "a driver" : "the driver " + driver);
    }
    case CauseCategory::OtherThread:
    {
        const std::string_view verb = several ? "were" : "was";
        return "waiting for " + who() + (cause.what == SegmentKind::Timer ? std::format(", which {} asleep", verb) : cause.what == SegmentKind::Running ? std::format(", which {} still working", verb)
            : cause.what == SegmentKind::Ready ? std::format(", which {} waiting in a loop", verb) : "");
    }
    // The thread that waited for the disk may not be the one that presents, but another one that it was waiting for.
    case CauseCategory::Disk:
        if (cause.what == SegmentKind::FileCall)
            return "waiting for Windows to answer about a file" + inFiles + (!known || several || cause.thread == presenter.thread ? "" : ", asked for by " + threadObject(trace, home, cause.thread)) + ", without the disk being the reason";
        return (!known || several || cause.thread == presenter.thread ? "waiting for the disk" : "waiting for disk access by " + threadObject(trace, home, cause.thread)) + inFiles;
    case CauseCategory::HardFault:
        return !known || several || cause.thread == presenter.thread ? "reading memory back from disk" + inFiles : "memory that " + threadObject(trace, home, cause.thread) + " had to read back from disk" + inFiles;
    case CauseCategory::Gpu:
        if (cause.what == SegmentKind::VideoMemory)
            return (known && !several && cause.thread != presenter.thread ? "waiting for " + threadObject(trace, home, cause.thread) + ", which was waiting for" : std::string("waiting for")) + " video memory to be ready";
        return cause.process == home ? "waiting for the graphics card to finish the work of the program itself" : "waiting while the graphics card worked for " + otherProcess(trace, home, cause.process);
    case CauseCategory::DeliberateWait:
        if (cause.what == SegmentKind::Ready) return "waiting in a loop, for something the capture does not show";
        return cause.what == SegmentKind::Vsync ? "waiting for the screen to refresh" : "sleeping on a timer: either the program asked for a longer pause or the timer fired late";
    case CauseCategory::Unknown:        break;
    }
    return "something the capture does not explain";
}

std::string culpritShortText(const Trace& trace, Presenter presenter, const FrameCause& cause, FrameNamer& namer)
{
    if (cause.category == CauseCategory::Unknown) return {};
    if (cause.category == CauseCategory::Interrupt)
    {
        const std::string& name = namer.name(cause.routine);
        return moduleOf(name).empty() || name[0] == '?' ? name : std::string(moduleOf(name));
    }
    if (isKnownThread(trace, cause.thread) && trace.processOf(cause.thread) == presenter.process)
    {
        if (cause.category == CauseCategory::OtherThread || cause.category == CauseCategory::Preempted)
            if (const ThreadSplit split = splitByThread(trace, cause.threads); split.several) return split.top + " and others";
        return cause.thread == presenter.thread ? std::string() : trace.threads[cause.thread].name.empty() ? "thread " + threadLabel(trace, cause.thread) : threadLabel(trace, cause.thread);
    }
    return cause.process == presenter.process || cause.process >= trace.processes.size() ? std::string() : processLabel(trace.processes[cause.process]);
}

FrameCause asCause(const CauseTotal& total)
{
    return { .category = total.category, .what = total.what, .process = total.process, .thread = total.thread, .routine = total.routine, .threads = total.threads, .creatingPipelines = total.creatingPipelines };
}

std::string rhythmText(const Trace& trace, const Periodicity& period)
{
    if (!period.period) return {};
    const double ms = trace.ms(period.period);
    return ms >= 1000 ? std::format("every {:.2f} s", ms / 1000) : std::format("every {:.0f} ms", ms);
}

std::string missingDataText(const Trace& trace)
{
    std::string text;
    if (trace.fileEnd == FileEnd::NeverClosed)
        text = "This capture was never finished: it is still being recorded, or the recording was interrupted. The last part is missing, and it is not the same on every CPU, so the times are partial.";
    if (trace.fileEnd == FileEnd::CutShort) text = "This file is shorter than it says, as when a copy does not finish: the last part of the capture is missing.";
    if (!trace.eventsLost && !trace.buffersLost) return text;
    if (!text.empty()) text += ' ';
    text += trace.eventsLost ? countText(trace.eventsLost, "event was", "events were") : countText(trace.buffersLost, "buffer was", "buffers were");
    return text + " lost while recording: the times are partial and there may be gaps.";
}

std::string slowRuleText(const FrameBlameOptions& options)
{
    return std::format("more than {:.0f}% and {} ms longer than the frames around it", 100 * (options.ratio - 1), options.extraMs);
}

std::string noSlowFramesText(const FrameBlameOptions& options)
{
    return "Each frame is only compared with its neighbours: none took " + slowRuleText(options) + ". A game that runs slowly all the time has no slow frames either.";
}

std::string workSummary(const SequenceBlame& blame, const CauseTotal& total)
{
    size_t led = 0, slowerCore = 0, otherCache = 0;
    std::map<WorkCause, size_t> found;
    for (const SlowFrame& slow : blame.slow)
    {
        if (slow.causes.empty() || slow.category == CauseCategory::Unknown || idOf(slow.causes[0]) != idOf(total)) continue;
        ++led;
        if (slow.causes[0].work.cause != WorkCause::Unknown) ++found[slow.causes[0].work.cause];
        slowerCore += slow.causes[0].work.core.kind == CoreChange::Kind::SlowerCore;
        otherCache += slow.causes[0].work.core.kind == CoreChange::Kind::OtherCache;
    }
    std::string where;
    if (slowerCore * 2 > led) where = std::format(" In {} of the {} it leads, it ran on a slower kind of core than it usually does.", countText(slowerCore), countText(led, "frame", "frames"));
    else if (otherCache * 2 > led) where = std::format(" In {} of the {} it leads, it ran away from the L3 cache that it usually has.", countText(otherCache), countText(led, "frame", "frames"));
    if (found.empty()) return where;
    const auto& [cause, frames] = *std::ranges::max_element(found, {}, [](const auto& entry) { return entry.second; });
    if (cause == WorkCause::Several || frames * 2 <= led) return where;
    const std::string_view what = cause == WorkCause::MoreWork ? "it ran more instructions than usual: more work, or waiting in a loop"
        : cause == WorkCause::SlowerWork ? "it did about the same work, but each instruction took longer" : "it did about the same work, but the processor ran at a lower clock speed";
    return where + std::format(" In {} of the {} it leads, {}.", countText(frames), countText(led, "frame", "frames"), what);
}

StutterVerdict stutterVerdict(const Trace& trace, const SequenceBlame& blame, FrameNamer& namer, const SeenCheck& seen, std::span<const Finding> costs, const FrameBlameOptions& options)
{
    const uint32_t home = blame.sequence.process;
    const std::string program = home < trace.processes.size() ? trace.processes[home].name : "this program";
    const int64_t lost = timeLost(blame);
    int64_t measured = 0;
    uint64_t judged = 0, timed = 0, pauses = 0, idle = 0, away = 0, unjudged = 0;
    for (const FrameWindow& f : blame.sequence.frames)
    {
        if (f.verdict == FrameVerdict::Pause) ++pauses;
        else if (f.verdict == FrameVerdict::Idle) ++idle;
        else if (f.verdict == FrameVerdict::Away) ++away;
        else
        {
            ++(f.verdict == FrameVerdict::NotJudged ? unjudged : judged);
            // Its time is known and counts in the figures, even if there is nothing to compare it with.
            if (f.t1 > f.t0) ++timed, measured += f.t1 - f.t0;
        }
    }
    const std::string average = judged ? timeText(trace, measured / (int64_t)timed) : "";

    StutterVerdict verdict;
    if (!judged)
    {
        verdict.title = "Not enough frames to judge";
        verdict.summary = std::format("{} drew {}. A frame is only judged against at least {} others around it.",
            program, countText(blame.sequence.frames.size(), "frame", "frames"), options.minNeighbours);
    }
    else if (blame.slow.empty())
    {
        verdict.title = pauses ? "No slow frames, but " + countText(pauses, "long pause", "long pauses") : "No slow frames";
        verdict.summary = std::format("{} of {} were measured over {}, {} on average. {}",
            countText(timed, "frame", "frames"), program, timeText(trace, measured), average, noSlowFramesText(options));
    }
    else
    {
        verdict.title = std::format("{} cost {}", countText(blame.slow.size(), "slow frame", "slow frames"), timeText(trace, lost));
        const CauseTotal* top = blame.causes.empty() ? nullptr : &blame.causes[0];
        const std::string measuredText = std::format("All the time lost is {} of the {} measured.", shareText((double)lost, (double)measured), timeText(trace, measured));
        std::vector<Finding> ofSlow;
        for (const Finding& cost : costs) if (cost.tone == FindingTone::Hurts && cost.share > 0) ofSlow.push_back(cost);
        if (!ofSlow.empty())
        {
            const MainCause main = mainCauseOf(ofSlow, blame);
            verdict.summary = std::format("{}. {}", main.text, measuredText);
            // The details that follow are about the largest part of the cause just named.
            const auto part = !main.finding || main.finding->causes.empty() ? blame.causes.end()
                : std::ranges::find_if(blame.causes, [&](const CauseTotal& total) { return idOf(total) == main.finding->causes[0]; });
            top = part == blame.causes.end() ? nullptr : &*part;
            StackReader reader(trace, namer);
            if (top)
                if (const auto recognized = evidenceOf(trace, blame, *top, reader).recognize()) verdict.summary += " " + recognized->text;
            if (top) verdict.summary += workSummary(blame, *top);
            if (std::ranges::contains(ofSlow, FindingKind::Unexplained, &Finding::kind))
                if (const std::string reason = unexplainedReason(trace, blame.slow); !reason.empty()) verdict.summary += " " + reason;
        }
        else if (!top || blame.unexplained >= top->excess)
            verdict.summary = std::format("The capture does not explain {} of it. {} {}", shareText((double)blame.unexplained, (double)lost), unexplainedReason(trace, blame.slow), measuredText);
        else
        {
            StackReader reader(trace, namer);
            const CauseEvidence evidence = evidenceOf(trace, blame, *top, reader);
            const std::string phrase = causePhrase(trace, presenterOf(trace, blame.slow[0]), asCause(*top), namer, filesText(trace, evidence.files()));
            const std::string share = shareText((double)top->excess, (double)lost);
            verdict.summary = top->excess * 2 > lost
                ? std::format("Most of it ({}) went to {}. {}", share, phrase, measuredText)
                : std::format("There is no single culprit. The largest part ({}) went to {}. {}", share, phrase, measuredText);
            if (auto recognized = evidence.recognize()) verdict.summary += " " + recognized->text;
            verdict.summary += workSummary(blame, *top);
        }
        if (blame.period.period)
            verdict.summary += std::format(" They come with a rhythm, one {}, which points to something periodic.", rhythmText(trace, blame.period));
        const size_t all = blame.slow.size();
        verdict.confidence = all == 1 ? (blame.conclusive ? "The diagnosis is conclusive." : "The diagnosis is not conclusive.")
            : blame.conclusive == all ? std::format("All {} diagnoses are conclusive.", countText(all))
            : !blame.conclusive ? std::format("None of the {} diagnoses is conclusive.", countText(all))
            : std::format("{} of the {} diagnoses are conclusive.", countText(blame.conclusive), countText(all));
    }

    if (const std::string missing = missingDataText(trace); !missing.empty()) verdict.notes.push_back(missing + " No diagnosis is conclusive.");
    if (judged) verdict.notes.append_range(systemNotes(trace, home, blame.sequence.frames.front().t0, blame.sequence.frames.back().t1));
    if (idle) verdict.notes.push_back(std::format("{} only draws when something changes. The {} in which it had nothing to draw {} not counted as stutters.",
        program, idle == 1 ? "gap" : countText(idle) + " gaps", idle == 1 ? "is" : "are"));
    if (away) verdict.notes.push_back(std::format("{} drawn while another program was in front of the game {} not counted, because many games slow down on purpose meanwhile.",
        countText(away, "frame", "frames"), away == 1 ? "is" : "are"));
    if (judged && trace.ms(measured) < 1000 * kShortCaptureSeconds)
        verdict.notes.push_back(std::format("Only {} of frames were measured: a stutter that happens now and then may be missing.", timeText(trace, measured)));
    if (pauses) verdict.notes.push_back(std::format("{} longer than {:.0f} s not counted as stutters, and the cause was not judged: it can be loading, a menu or a hidden window, but also a freeze.",
        countText(pauses, "pause", "pauses"), options.pauseMs / 1000));
    const DisplayCheck& display = blame.display;
    // A game that draws more frames than the screen can show is not a reason for a warning.
    if (seen.misleads() || display.rhythmDiffers)
    {
        std::string why;
        if (seen.seen == Seen::PartlyHidden) why = std::format("The game was not on the screen for {:.1f} s: ", seen.hiddenSeconds);
        if (seen.misleads()) why += std::format("{} of {} never reached the screen", countText(seen.lost), countText(seen.known, "frame", "frames"));
        if (display.rhythmDiffers) why += std::format("{}{} of the {} came while the screen kept its usual pace", why.empty() ? "" : ", and ",
            countText(display.notSeen), countText(blame.slow.size(), "slow frame", "slow frames"));
        verdict.notes.push_back(why + ". The times measured here are those at which the game hands over its frames (Present), and in this capture they do not represent what was seen.");
    }
    // The first and last frames of a capture are never judged: only a larger number of them is worth a mention.
    if (judged && unjudged > 2 && unjudged * 20 > judged) verdict.notes.push_back(std::format("{} could not be judged: too few others around them.", countText(unjudged, "frame", "frames")));
    return verdict;
}

namespace
{
struct SettingName { std::string_view key; const char* title; };
constexpr SettingName kSettings[] = {
    { "os_build", "Windows build" }, { "os_version", "Windows version" }, { "cpu", "Processor" }, { "cpu_mhz", "Normal speed of the processor (MHz)" }, { "logical_cpus", "Logical CPUs in use" },
    { "ram_mb", "Memory (MB)" }, { "gpu", "Graphics card" }, { "gpu_driver", "Graphics driver" }, { "hags", "Hardware-accelerated GPU scheduling" },
    { "game_mode", "Windows Game Mode" }, { "vbs", "Virtualization-based security" }, { "hvci", "Memory integrity" }, { "power_plan", "Power plan" },
    { "timer_resolution_ms", "Timer resolution (ms)" }, { "display", "Resolution and refresh rate" }, { "display_max_hz", "Fastest refresh rate of the screen (Hz)" }, { "shared_cores", "CPUs that share a core" },
    { "core_kinds", "Kinds of core" }, { "l3_caches", "L3 caches" }, { "gpu_other", "Other graphics cards" }, { "display_other", "Other screens" }, { "capture_profile", "What was recorded" },
    { "capture_mode", "Recording mode" }, { "sample_hz", "CPU readings per second" }, { "hardware_counters", "Hardware counters" }, { "capture_network", "Network traffic recorded" }, { "capture_audio", "Sound dropouts recorded" },
    { "capture_files", "Calls to the file system recorded" }, { "capture_input", "Input latency recorded" }, { "capture_allocations", "Requests for memory recorded" }, { "capture_pipelines", "Pipelines of Direct3D 12 recorded" },
    { "capture_priorities", "Changes of priority recorded" }, { "capture_mmcss", "Use of MMCSS recorded" },
    { "sampled_counter", "Counter sampled by code" } };
}

std::string settingTitle(const std::string& key)
{
    constexpr std::string_view kDisk = "disk_";
    if (key.starts_with(kDisk)) return "Disk " + key.substr(kDisk.size());
    auto known = std::ranges::find(kSettings, key, &SettingName::key);
    return known == std::end(kSettings) ? key : known->title;
}
}

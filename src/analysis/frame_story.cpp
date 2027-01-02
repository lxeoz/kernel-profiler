#include "analysis/frame_story.h"
#include "analysis/cause_evidence.h"
#include "analysis/culprit_names.h"
#include "analysis/diagnosis_text.h"
#include "analysis/file_costs.h"
#include "analysis/formatters.h"
#include "analysis/function_costs.h"
#include "analysis/game_steps.h"
#include "analysis/idle_states.h"
#include "analysis/system_notes.h"
#include "analysis/thread_use.h"
#include "base/text.h"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <set>

namespace kprof
{
namespace
{
constexpr size_t kMaxFunctions = 5;
constexpr ptrdiff_t kMaxUnexplainedSteps = 3;
constexpr int64_t kWorthTelling = 20;       // with less than one part in this many of the delay, a cause is only noise next to the main one

// What a wait that is only a consequence was for.
std::string_view nextTurn(const FrameCause& cause) { return cause.what == SegmentKind::Vsync ? "refresh of the screen" : "turn of the frame limiter"; }

std::vector<std::string> stackNames(const Trace& trace, int32_t stack, FrameNamer& namer)
{
    std::vector<std::string> names;
    if (stack < 0 || (size_t)stack >= trace.stacks.size()) return names;
    for (Frame frame : trace.stacks[(size_t)stack]) names.push_back(namer.name(frame));
    return names;
}

bool ofDirect3D(const std::string& name)
{
    return std::ranges::any_of(std::array<std::string_view, 4>{ "d3d12.dll", "d3d12core.dll", "d3d11.dll", "dxgi.dll" }, [&](std::string_view module) { return equalsNoCase(moduleOf(name), module); });
}

// The function of the program where the wait started: ", inside Renderer::draw". Empty if it is not known.
// pastDirect3D: skips Direct3D too, for waits that are always inside it, where only its caller says something.
std::string placeText(const std::vector<std::string>& stack, bool pastDirect3D = false)
{
    auto own = std::ranges::find_if(stack, [&](const std::string& name) { return !isSystemFunction(name) && !(pastDirect3D && ofDirect3D(name)); });
    return own == stack.end() || !isNamed(*own) ? std::string() : ", inside " + functionText(*own);
}

// Turns the chain of waits of a slow frame into steps. The figures of a step add up every segment of the cause in that
// thread; its times go from the start of the first one to the end of the last one.
class StoryTeller
{
public:
    StoryTeller(const Trace& trace, const SlowFrame& slow, FrameNamer& namer, StackReader& reader)
        : trace_(trace), slow_(slow), chain_(slow.chain), namer_(namer), reader_(reader), presenter_(presenterOf(trace, slow)), home_(presenter_.process) {}

    CauseStory tell(uint32_t index) const
    {
        const FrameCause& cause = slow_.causes[index];
        CauseStory story{ .cause = index };
        story.title = causeTitle(cause, presenter_);
        story.meaning = causeMeaning(cause, presenter_, splitByThread(trace_, cause.threads).several);
        if (const std::string split = threadSplitText(trace_, cause); !split.empty()) story.split = std::format("By thread: {}.", split);
        story.summary = cause.typical * 50 < cause.total
            ? std::format("{} that a normal frame does not have.", timeText(trace_, cause.excess))
            : std::format("{} instead of the usual {}: {} more.", timeText(trace_, cause.total), timeText(trace_, cause.typical), timeText(trace_, cause.excess));
        if (cause.induced) story.summary += " It follows from the rest: a frame that is already late has to wait for the next " + std::string(nextTurn(cause)) + ".";
        story.work = workText(trace_, cause.work);
        if (cause.segments.empty()) return story;

        const uint32_t hop = mainHop(cause);
        addWaits(story, hop);
        std::vector<uint32_t> here;
        int64_t covered = 0;
        for (uint32_t i : cause.segments)
            if (chain_.segments[i].hop == hop) { here.push_back(i); covered += length(i); }
        story.steps.push_back(lastStep(cause, here, covered));
        if (cause.total - covered > cause.total / 10)
            story.steps.back().detail += (story.steps.back().detail.empty() ? "" : " · ") + timeText(trace_, cause.total - covered) + " more in other waits of this frame";

        addFunctions(story, cause);
        CauseEvidence evidence(trace_, reader_);
        evidence.add(slow_, cause);
        if (auto recognized = evidence.recognize()) story.recognized = std::move(recognized->text);
        return story;
    }

    CauseStory tellUnexplained() const
    {
        const FrameCause& cause = slow_.unexplained;
        CauseStory story{ .title = "Unexplained" };
        story.meaning = causeMeaning(cause, presenter_);
        story.summary = timeText(trace_, cause.excess) + " that the capture cannot account for.";
        if (const std::string reason = unexplainedReason(trace_, { &slow_, 1 }); !reason.empty()) story.summary += " " + reason;
        for (uint32_t i : cause.segments)
        {
            const ChainSegment& s = chain_.segments[i];
            if (&i - cause.segments.data() == kMaxUnexplainedSteps || length(i) * 10 < cause.excess) break;
            // The waits that lead to the first segment are enough to show how the frame depended on that thread.
            if (story.steps.empty()) addWaits(story, s.hop);
            StoryStep step = stepAt({ &i, 1 });
            step.waitedIn = waitStack(s.run);
            step.text = std::format("{} was stopped for {}{}: {}.", threadSubject(trace_, home_, s.thread, true), timeText(trace_, length(i)),
                placeText(step.waitedIn), unknownReasonText(trace_, s));
            story.steps.push_back(std::move(step));
        }
        return story;
    }

private:
    int64_t length(uint32_t segment) const { return chain_.segments[segment].t1 - chain_.segments[segment].t0; }

    // The step of the chain where the cause takes the most in all, not the one with the longest single segment, because
    // interrupts often cut work into pieces.
    uint32_t mainHop(const FrameCause& cause) const
    {
        std::vector<int64_t> byHop(chain_.hops.size());
        for (uint32_t i : cause.segments) byHop[chain_.segments[i].hop] += length(i);
        return (uint32_t)(std::ranges::max_element(byHop) - byHop.begin());
    }

    std::vector<std::string> waitStack(uint32_t run) const
    {
        return run < trace_.schedule.runs.size() ? stackNames(trace_, trace_.schedule.runs[run].stack, namer_) : std::vector<std::string>();
    }

    // One step for each wait from the presenting thread down to the target. What a wait led to is contiguous, so its time goes
    // from the first to the last segment below it.
    void addWaits(CauseStory& story, uint32_t target) const
    {
        std::vector<uint32_t> path;
        for (uint32_t hop = target; chain_.hops[hop].parent != kNoIndex; hop = chain_.hops[hop].parent) path.push_back(hop);
        for (uint32_t hop : std::views::reverse(path))
        {
            StoryStep step{ .kind = SegmentKind::Unknown, .t0 = INT64_MAX, .t1 = INT64_MIN };
            for (const ChainSegment& s : chain_.segments)
            {
                uint32_t up = s.hop;
                while (up != hop && up != kNoIndex) up = chain_.hops[up].parent;
                if (up != hop) continue;
                step.t0 = std::min(step.t0, s.t0);
                step.t1 = std::max(step.t1, s.t1);
            }
            if (step.t1 <= step.t0) continue;
            step.thread = chain_.hops[chain_.hops[hop].parent].thread;
            step.waitedIn = waitStack(runAfterWake(step.thread, chain_.hops[hop].wake));
            step.text = std::format("{} waited {} for {}{}.", threadSubject(trace_, home_, step.thread, true), timeText(trace_, step.t1 - step.t0),
                threadSubject(trace_, home_, chain_.hops[hop].thread, false), placeText(step.waitedIn));
            if (const uint32_t call = chain_.hops[hop].call; call != kNoIndex) step.detail = "It was " + callTitle(trace_, call);
            story.steps.push_back(std::move(step));
        }
    }

    uint32_t runAfterWake(uint32_t thread, uint32_t wake) const
    {
        const Schedule& schedule = trace_.schedule;
        if (wake >= schedule.wakes.size()) return kNoIndex;
        auto runs = schedule.ofThread(thread);
        auto next = std::ranges::partition_point(runs, [&](uint32_t i) { return schedule.runs[i].t0 < schedule.wakes[wake].time; });
        return next != runs.end() && schedule.runs[*next].wake == wake ? *next : kNoIndex;
    }

    // Who had the CPU: one thread, or several with the part of each.
    std::string takers(const FrameCause& cause) const
    {
        const ThreadSplit split = splitByThread(trace_, cause.threads);
        return split.several ? threadsText(trace_, home_, cause.process, split) : threadSubject(trace_, home_, cause.thread, false);
    }

    StoryStep stepAt(std::span<const uint32_t> segments) const
    {
        const ChainSegment& longest = chain_.segments[segments[0]];
        StoryStep step{ .kind = longest.kind, .t0 = longest.t0, .t1 = longest.t1, .thread = longest.thread };
        for (uint32_t i : segments)
        {
            step.t0 = std::min(step.t0, chain_.segments[i].t0);
            step.t1 = std::max(step.t1, chain_.segments[i].t1);
        }
        return step;
    }

    template <class CpuOf> void setCpu(StoryStep& step, std::span<const uint32_t> segments, CpuOf cpuOf) const
    {
        step.cpu = cpuOf(chain_.segments[segments[0]]);
        for (uint32_t i : segments) if (cpuOf(chain_.segments[i]) != step.cpu) { step.cpu = kNoIndex; break; }
        if (step.cpu != kNoIndex) step.detail += (step.detail.empty() ? "" : " · ") + std::format("CPU {}", step.cpu);
    }

    // How many different values a member has among the segments, without the unknown ones.
    template <class Member> size_t distinct(std::span<const uint32_t> segments, Member member) const
    {
        std::set<uint32_t> seen;
        for (uint32_t i : segments) if (chain_.segments[i].*member != kNoIndex) seen.insert(chain_.segments[i].*member);
        return seen.size();
    }

    // The priorities that a thread without a CPU and the one that had it were running at. Empty if they are not known.
    std::string prioritiesText(const ChainSegment& ready) const
    {
        const auto& all = trace_.schedule.runs;
        const auto runs = trace_.schedule.ofThread(ready.thread);
        const auto next = std::ranges::partition_point(runs, [&](uint32_t i) { return all[i].t0 < ready.t1; });
        // A thread that lost its CPU did it with the priority that it had there. One that was waiting got its own when it was woken.
        const uint32_t own = next != runs.begin() && all[*std::prev(next)].end == RunEnd::Preempted ? *std::prev(next) : next != runs.end() ? *next : kNoIndex;
        const auto mine = priorityOf(trace_, own), other = priorityOf(trace_, ready.run);
        if (!mine || !other) return {};
        return *mine == *other ? std::format("Both had priority {}, and threads of equal priority take turns", *mine)
            : std::format("Its priority was {}, and that of the thread with the CPU {}", *mine, *other);
    }

    // segments: those of the cause in one thread, longest first. ticks: the sum of their lengths.
    StoryStep lastStep(const FrameCause& cause, std::span<const uint32_t> segments, int64_t ticks) const
    {
        const ChainSegment& longest = chain_.segments[segments[0]];
        StoryStep step = stepAt(segments);
        const std::string who = threadSubject(trace_, home_, longest.thread, true), lasted = timeText(trace_, ticks);
        auto runCpu = [&](const ChainSegment& s) { return s.run < trace_.schedule.runs.size() ? (uint32_t)trace_.schedule.runs[s.run].cpu : kNoIndex; };

        switch (longest.kind)
        {
        case SegmentKind::Running:
        {
            step.text = std::format("{} was running on the CPU for {}.", who, lasted);
            setCpu(step, segments, runCpu);
            break;
        }
        case SegmentKind::Ready:
        {
            int64_t idle = 0, forbidden = 0;
            for (uint32_t i : segments) idle += chain_.segments[i].idleElsewhere, forbidden += chain_.segments[i].idleForbidden;
            if (longest.yielded)
            {
                step.text = segments.size() > 1 ? std::format("{} was waiting in a loop and let others use its CPU {} times, {} in total.", who, segments.size(), lasted)
                    : std::format("{} was waiting in a loop and let others use its CPU for {}.", who, lasted);
                step.detail = "Programs do this (yielding) until something is ready, but the capture does not say what";
            }
            else if (cause.category == CauseCategory::SchedulerDelay)
                step.text = std::format("{} was ready to run for {}, but its CPU was idle and took that long to let it in.", who, lasted);
            else
            {
                step.text = std::format("{} was ready to run, but {} kept its CPU busy for {}.", who, takers(cause), lasted);
                step.thread = cause.thread;
                step.detail = prioritiesText(longest);
                const char* other = nullptr;
                if (idle * 2 > ticks) other = longest.affinityKnown ? "Another CPU that its affinity allows was idle meanwhile"
                    : "Another CPU was idle meanwhile, but the capture does not say whether the thread was allowed to use it";       // only a hint
                else if (forbidden * 2 > ticks) other = "Another CPU was idle meanwhile, but the affinity of this thread does not allow it";
                if (other) step.detail += (step.detail.empty() ? "" : " · ") + std::string(other);
            }
            setCpu(step, segments, runCpu);
            if (const uint32_t state = longest.run < trace_.schedule.runs.size() ? trace_.schedule.runs[longest.run].idleState : 0u; state && cause.category == CauseCategory::SchedulerDelay)
                step.detail += std::format("{}It was {}, and the deeper it sleeps the longer it takes to start", step.detail.empty() ? "" : " · ", idleStateText(state));
            break;
        }
        case SegmentKind::Interrupt:
        {
            const size_t times = distinct(segments, &ChainSegment::interrupt);
            const Interrupt& interrupt = trace_.interrupts[longest.interrupt];
            const std::string& routine = namer_.name(cause.routine);
            step.interrupt = longest.interrupt;
            const std::string driver = driverTitle(routine);
            step.text = std::format("{} interrupted the CPU of {} {}.", driver.empty() ? "A driver" : driver,
                threadSubject(trace_, home_, longest.thread, false), times > 1 ? std::format("{} times, {} in total", times, lasted) : "for " + lasted);
            const std::string function = isNamed(routine) ? functionText(routine) : routine;
            step.detail = interrupt.isr ? std::format("In {}, which answers the interrupt itself (ISR)", function) : std::format("In {}, the work that the interrupt left for a moment later (DPC)", function);
            setCpu(step, segments, [&](const ChainSegment& s) { return trace_.interrupts[s.interrupt].cpu; });
            break;
        }
        case SegmentKind::Disk:
        case SegmentKind::HardFault:
        {
            const size_t times = distinct(segments, &ChainSegment::io);
            step.waitedIn = waitStack(longest.run);
            step.io = longest.io;
            const std::string place = placeText(step.waitedIn);
            const std::vector<FileShare> shares = filesOf(trace_, chain_, segments);
            const std::string files = filesText(trace_, shares);
            for (const FileShare& share : shares)
                if (share.file != kNoIndex) step.files.push_back({ fileName(trace_, share.file), narrow(trace_.files[share.file]), share.operations, share.ticks });
            if (longest.kind == SegmentKind::HardFault)
                step.text = std::format("{} touched memory that was not in RAM and waited {} for it to be read from {}{}.", who, lasted, files.empty() ? "disk" : files, place);
            else
            {
                const IoOperation* io = longest.io != kNoIndex ? &trace_.schedule.io[longest.io] : nullptr;
                const std::string asker = io && io->thread != longest.thread ? threadSubject(trace_, home_, io->thread, false) : "";
                if (io && io->kind == IoKind::Flush)
                    step.text = std::format("{} waited {} for the disk to finish storing what had been written{}{}.", who, lasted, asker.empty() ? "" : ", which " + asker + " asked for", place);
                else if (files.empty())
                    step.text = std::format("{} waited {} for the disk to {}{}{}.", who, lasted, io && io->kind == IoKind::Write ? "write" : "read", asker.empty() ? "" : " what " + asker + " asked for", place);
                else step.text = std::format("{} waited {} for the disk to {} {}{}{}.", who, lasted, io && io->kind == IoKind::Write ? "write" : "read", files, asker.empty() ? "" : ", which " + asker + " asked for", place);
            }
            if (longest.io != kNoIndex)
            {
                const IoOperation& io = trace_.schedule.io[longest.io];
                const std::string size = io.kind == IoKind::Flush ? "" : sizeText(io.bytes);
                step.detail = times > 1 ? std::format("{} operations, the slowest {}{}", times, timeText(trace_, io.t1 - io.t0), size.empty() ? "" : " (" + size + ")")
                    : size.empty() ? std::string("One order to store everything") : "One operation of " + size;
                if (!trace_.fileNames && io.kind != IoKind::Flush) step.detail += " · File names were not recorded";
            }
            break;
        }
        case SegmentKind::FileCall:
        {
            const size_t times = distinct(segments, &ChainSegment::call);
            step.waitedIn = waitStack(longest.run);
            const std::vector<FileShare> shares = filesOf(trace_, chain_, segments);
            for (const FileShare& share : shares)
                if (share.file != kNoIndex) step.files.push_back({ fileName(trace_, share.file), narrow(trace_.files[share.file]), share.operations, share.ticks });
            step.text = times > 1 ? std::format("{} waited {} in {} calls about files: {}{}.", who, lasted, times, filesText(trace_, shares), placeText(step.waitedIn))
                : std::format("{} waited {} {} {}{}.", who, lasted, callText(trace_.fileCalls[longest.call].kind), fileTitle(trace_, trace_.fileCalls[longest.call].file), placeText(step.waitedIn));
            step.detail = "No disk was busy with it: an antivirus that looks at the file first, or another program that has it, look like this";
            if (times > 1) step.detail += ". The slowest was " + callTitle(trace_, longest.call);
            break;
        }
        case SegmentKind::Gpu:
            step.waitedIn = waitStack(longest.run);
            step.text = cause.process == home_
                ? std::format("{} waited {} for the graphics card to finish what the program had sent it{}.", who, lasted, placeText(step.waitedIn))
                : std::format("{} waited {} while the graphics card worked for {}{}.", who, lasted, otherProcess(trace_, home_, cause.process), placeText(step.waitedIn));
            if (longest.packet != kNoIndex && trace_.graphics.packets[longest.packet].estimated)
                step.detail = "When the graphics card started that work is an estimate";
            break;
        case SegmentKind::VideoMemory:
        {
            const uint64_t bytes = memoryAskedFor(trace_, chain_, segments);
            const std::string memory = (bytes ? sizeText(bytes) + " of " : std::string()) + "video memory";
            step.waitedIn = waitStack(longest.run);
            step.text = trace_.graphics.memoryWaits[longest.memoryWait].thread != kNoIndex
                ? std::format("{} waited {} for {} to be ready{}.", who, lasted, memory, placeText(step.waitedIn, true))
                : std::format("{} waited {} for the graphics card, which could not go on until {} was ready{}.", who, lasted, memory, placeText(step.waitedIn, true));
            step.detail = "Windows was preparing it. The capture does not say whether it was new or had been moved out of the graphics card";
            break;
        }
        case SegmentKind::Timer:
            step.waitedIn = waitStack(longest.run);
            step.text = segments.size() > 1
                ? std::format("{} slept {} times, {} in total, until a timer woke it{}.", who, segments.size(), lasted, placeText(step.waitedIn))
                : std::format("{} slept for {} until a timer woke it{}.", who, lasted, placeText(step.waitedIn));
            step.detail = "It can be a frame limiter, a sleep or a timeout";
            break;
        case SegmentKind::Vsync:
            step.waitedIn = waitStack(longest.run);
            step.text = std::format("The work was done, and {} waited {} for the screen to refresh.", threadSubject(trace_, home_, longest.thread, false), lasted);
            break;
        case SegmentKind::Unknown:
            break;
        }
        return step;
    }

    void addFunctions(CauseStory& story, const FrameCause& cause) const
    {
        std::vector<uint32_t> samples = causeSamples(trace_, slow_, cause);
        story.samples = (uint32_t)samples.size();
        if (samples.empty()) return;
        for (const FunctionCost& f : topBySelf(functionCosts(trace_, samples, namer_), kMaxFunctions))
            if (f.self) story.functions.push_back({ f.name, f.self });
        if (story.functions.empty() || cause.category == CauseCategory::Interrupt) return;
        const HotFunction& hottest = story.functions[0];
        if (!isNamed(hottest.name) || hottest.samples * 2 < story.samples) return;
        std::string& text = story.steps.back().text;
        text.pop_back();
        text += std::format("{} {}.", cause.category == CauseCategory::Preempted ? ", mostly running" : ", mostly in", functionText(hottest.name));
    }

    const Trace& trace_;
    const SlowFrame& slow_;
    const WakeChain& chain_;
    FrameNamer& namer_;
    StackReader& reader_;
    Presenter presenter_;
    uint32_t home_;
};
}

FrameStory frameStory(const Trace& trace, const SlowFrame& slow, FrameNamer& namer)
{
    FrameStory story;
    story.headline = std::format("{} instead of {}", timeText(trace, slow.window.t1 - slow.window.t0), timeText(trace, slow.typical));

    const FrameCause* main = slow.causes.empty() || slow.causes[0].induced ? nullptr : &slow.causes[0];
    const bool explained = main && slow.category != CauseCategory::Unknown;
    if (explained)
    {
        const std::string phrase = causePhrase(trace, presenterOf(trace, slow), *main, namer, filesText(trace, filesOf(trace, slow.chain, main->segments)));
        // Other parts of the frame may have been shorter than usual, and then the cause takes more than the whole delay.
        story.summary = main->excess > slow.excess
            ? std::format("{} {}, {} more than usual: the rest of the frame made up for {} of it.", slow.conclusive() ? "It comes from" : "It seems to come from",
                phrase, timeText(trace, main->excess), timeText(trace, main->excess - slow.excess))
            : std::format("{} of the delay {} {}.", timeText(trace, main->excess), slow.conclusive() ? "went to" : "seem to have gone to", phrase);
    }
    else if (isMostlyUnexplained(slow)) story.summary = "The capture does not show what caused most of this delay.";
    else
    {
        // Most of it is explained, but no cause took more than what is not.
        const std::string phrase = causePhrase(trace, presenterOf(trace, slow), *main, namer, filesText(trace, filesOf(trace, slow.chain, main->segments)));
        story.summary = std::format("Several causes add up, and none of them took most of this delay. {} went to {}, and {} are not explained.",
            timeText(trace, lostTo(slow, *main)), phrase, timeText(trace, lostTo(slow, slow.unexplained)));
    }
    if (explained)
        for (const FrameCause& cause : slow.causes)
            if (cause.induced && cause.excess * kWorthTelling >= slow.excess)
                story.summary += std::format(" The frame was late because of that, so it also had to wait {} more for the next {}.", timeText(trace, cause.excess), nextTurn(cause));
    if (explained && main->work.cause != WorkCause::Unknown) story.summary += std::format(" {}.", workTitle(main->work.cause));

    if (slow.doubts & kUnexplained)
    {
        const int64_t unexplained = lostTo(slow, slow.unexplained);
        story.doubts.push_back(unexplained >= slow.excess ? std::string("None of the delay is explained.") : std::format("{} of the {} of delay are unexplained.", timeText(trace, unexplained), timeText(trace, slow.excess)));
    }
    if (slow.doubts & kLostEvents) story.doubts.emplace_back("Part of the recording is missing, and may be missing from this chain.");
    if (slow.doubts & kFewReferences)
        story.doubts.push_back(std::format("Only {} around it to compare with.", countText(slow.references, "normal frame", "normal frames")));
    if (slow.doubts & kNotSeen) story.doubts.emplace_back("The screen kept its usual pace meanwhile: this delay in handing over a frame was probably not seen.");
    if (slow.doubts & kFewSamples)
        story.doubts.emplace_back("A thread seems to have been running for long, but the CPU readings hardly show it. The firmware of the PC or a virtual machine (hypervisor) may have stopped the CPU, which Windows cannot see.");

    if (auto frame = slow.window.frame; frame < trace.graphics.frames.size())
        story.notes = systemNotes(trace, trace.graphics.frames[frame].process, slow.window.t0, slow.window.t1);
    if (std::string parts = gamePartsText(trace, slow); !parts.empty()) story.notes.push_back(std::move(parts));

    StackReader reader(trace, namer);
    const StoryTeller teller(trace, slow, namer, reader);
    const int64_t worthTelling = std::max<int64_t>(slow.excess / kWorthTelling, 1);
    for (uint32_t i = 0; i < slow.causes.size(); ++i)
        if (i == 0 || slow.causes[i].excess >= worthTelling) story.causes.push_back(teller.tell(i));
    if (slow.unexplained.excess >= worthTelling)
        story.causes.insert(explained ? story.causes.end() : story.causes.begin(), teller.tellUnexplained());
    return story;
}
}

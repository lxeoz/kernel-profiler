#include "analysis/program_events.h"
#include "analysis/formatters.h"
#include "analysis/known_software.h"
#include "analysis/process_label.h"

#include <algorithm>
#include <format>
#include <span>

namespace kprof
{
namespace
{
// Noticing something and pressing the keys takes a while, so only the time before a mark counts.
constexpr double kReactionMs = 3000;
// A program that opens or closes keeps the PC busy for a moment before and after the event.
constexpr double kAroundMs = 500;

NearFrame frameBetween(const SequenceBlame& blame, int64_t t0, int64_t t1)
{
    NearFrame around;
    int64_t most = 0;
    for (const SlowFrame& slow : blame.slow)
        if (slow.window.t1 >= t0 && slow.window.t0 <= t1 && slow.excess > most)
            most = slow.excess, around = { slow.window.frame, slow.window.t0, slow.window.t1, true };
    if (around.slow) return around;
    for (const FrameWindow& f : blame.sequence.frames)
        if (f.t1 > f.t0 && !isGap(f.verdict) && f.t1 >= t0 && f.t0 <= t1 && f.t1 - f.t0 > around.t1 - around.t0) around = { f.frame, f.t0, f.t1, false };
    return around;
}

std::string threadName(const Trace& trace, uint32_t thread)
{
    const Thread& t = trace.threads[thread];
    return t.name.empty() ? std::format("Thread {}", t.tid) : t.name;
}

std::string label(const Trace& trace, uint32_t process)
{
    const Process& p = trace.processes[process];
    const Known* known = knownProcess(p.name);
    return known ? std::format("{} ({})", withLabel(p.name, known), p.pid) : processLabelWithPid(p);
}
}

uint32_t parentOf(const Trace& trace, uint32_t process)
{
    const Process& child = trace.processes[process];
    if (!child.parent) return kNoIndex;
    uint32_t parent = kNoIndex;
    for (uint32_t i = 0; i < trace.processes.size(); ++i)
    {
        const Process& p = trace.processes[i];
        // PIDs are reused: the parent is the process that had that PID when the child started.
        if (i != process && p.pid == child.parent && p.t0 <= child.t0 && p.t1 >= child.t0 && (parent == kNoIndex || p.t0 > trace.processes[parent].t0)) parent = i;
    }
    return parent;
}

std::vector<PcEvent> pcEvents(const Trace& trace, const SequenceBlame* frames)
{
    std::vector<PcEvent> events;
    const auto ticks = [&](double ms) { return (int64_t)(ms / 1000 * (double)trace.frequency); };
    for (int64_t time : trace.marks) events.push_back({ .time = time, .kind = PcEventKind::Marked });
    for (uint32_t i = 0; i < trace.processes.size(); ++i)
    {
        const Process& p = trace.processes[i];
        if (p.started && p.t0 >= trace.start) events.push_back({ .time = p.t0, .kind = PcEventKind::Opened, .process = i, .openedBy = parentOf(trace, i) });
        if (p.ended && p.t1 >= trace.start) events.push_back({ .time = p.t1, .kind = PcEventKind::Closed, .process = i });
    }
    if (frames)
        for (uint32_t i = 0; i < trace.focus.size(); ++i)
            if (const FocusChange& change = trace.focus[i]; change.time >= trace.start && (change.before == frames->sequence.process || change.now == frames->sequence.process))
                events.push_back({ .time = change.time, .kind = PcEventKind::Front, .process = frames->sequence.process, .change = i });
    std::ranges::stable_sort(events, {}, &PcEvent::time);
    if (!frames) return events;
    for (PcEvent& event : events)
    {
        if (event.kind == PcEventKind::Marked) event.around = frameBetween(*frames, event.time - ticks(kReactionMs), event.time);
        // For programs, only a slow frame is worth mentioning.
        else if (const NearFrame around = frameBetween(*frames, event.time - ticks(kAroundMs), event.time + ticks(kAroundMs)); around.slow) event.around = around;
    }
    return events;
}

std::vector<PcEvent> threadEvents(const Trace& trace, uint32_t process, const SequenceBlame* frames)
{
    std::vector<PcEvent> events;
    auto add = [&](const auto& changes, PcEventKind kind) {
        for (uint32_t i = 0; i < changes.size(); ++i)
            if (changes[i].time >= trace.start && trace.processOf(changes[i].thread) == process) events.push_back({ .time = changes[i].time, .kind = kind, .process = process, .change = i });
    };
    add(trace.priorities.multimedia, PcEventKind::Multimedia);          // first, because joining changes the priority
    add(trace.priorities.changes, PcEventKind::Priority);
    std::ranges::stable_sort(events, {}, &PcEvent::time);
    if (!frames) return events;
    const int64_t reach = (int64_t)(kAroundMs / 1000 * (double)trace.frequency);
    for (PcEvent& event : events)
        for (const SlowFrame& slow : frames->slow)
            if (slow.window.t1 >= event.time - reach && slow.window.t0 <= event.time + reach && slow.window.t1 - slow.window.t0 > event.around.t1 - event.around.t0)
                event.around = { slow.window.frame, slow.window.t0, slow.window.t1, true };
    return events;
}

std::string exitText(uint32_t code)
{
    if (!code) return "normally";
    // The codes that Windows itself uses to end a program. Any other one depends on the program.
    constexpr uint32_t kException = 0xC0000000, kControlC = 0xC000013A;
    if (code == kControlC) return "because it was told to (Ctrl+C)";
    if ((code & 0xF0000000) == kException) return std::format("because it crashed (0x{:08X})", code);
    return std::format("with the code {}", (int32_t)code);
}

namespace
{
std::string priorityText(const Trace& trace, const PriorityChange& change)
{
    std::string text = std::format("{}: base priority {} → {}", threadName(trace, change.thread), change.before, change.now);
    if (change.by >= trace.threads.size()) return text;
    const uint32_t by = trace.processOf(change.by);
    return text + ", set by " + (by == trace.processOf(change.thread) ? "the program itself" : label(trace, by));
}

std::string frontText(const Trace& trace, const PcEvent& event)
{
    const FocusChange& change = trace.focus[event.change];
    const std::string game = label(trace, event.process);
    if (change.now == event.process) return game + " came to the front";
    return game + " was no longer in front" + (change.now == kNoIndex ? std::string() : ": " + label(trace, change.now) + " took its place");
}

std::string multimediaText(const Trace& trace, uint32_t index)
{
    const std::vector<MultimediaChange>& all = trace.priorities.multimedia;
    const MultimediaChange& change = all[index];
    const std::string who = threadName(trace, change.thread);
    if (change.joined) return std::format("{}: joined MMCSS, the multimedia priority of Windows{}", who, change.task.empty() ? "" : ", as " + change.task);
    const bool seen = std::ranges::any_of(std::span(all).first(index), [&](const MultimediaChange& c) { return c.thread == change.thread && c.joined; });
    return who + ": left MMCSS, the multimedia priority of Windows" + (seen || !trace.complete() ? "" : ", which it had joined before the recording");
}
}

std::string pcEventText(const Trace& trace, const PcEvent& event)
{
    if (event.kind == PcEventKind::Priority) return priorityText(trace, trace.priorities.changes[event.change]);
    if (event.kind == PcEventKind::Multimedia) return multimediaText(trace, event.change);
    if (event.kind == PcEventKind::Front) return frontText(trace, event);
    if (event.kind == PcEventKind::Marked) return "You marked this moment";
    if (event.kind == PcEventKind::Closed) return label(trace, event.process) + " closed " + exitText(trace.processes[event.process].exitCode);
    return label(trace, event.process) + " opened" + (event.openedBy == kNoIndex ? std::string() : ", started by " + label(trace, event.openedBy));
}

std::string nearFrameText(const Trace& trace, const PcEvent& event)
{
    if (event.around.frame == kNoIndex) return {};
    const std::string length = timeText(trace, event.around.t1 - event.around.t0);
    const std::string what = event.around.slow ? "a slow frame of " + length : "no slow frame; the longest took " + length;
    if (event.time >= event.around.t0 && event.time <= event.around.t1) return what + ", right then";
    const bool before = event.around.t1 < event.time;
    return std::format("{}, {} {}", what, timeText(trace, before ? event.time - event.around.t1 : event.around.t0 - event.time), before ? "before" : "after");
}
}

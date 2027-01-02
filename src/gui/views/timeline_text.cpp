#include "gui/views/timeline_text.h"
#include "analysis/audio_use.h"
#include "analysis/cause_evidence.h"
#include "analysis/cpu_layout.h"
#include "analysis/culprit_names.h"
#include "analysis/diagnosis_text.h"
#include "analysis/file_costs.h"
#include "analysis/idle_states.h"
#include "analysis/frame_text.h"
#include "analysis/pc_use.h"
#include "analysis/pipeline_use.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "analysis/thread_use.h"
#include "base/text.h"
#include "gui/widgets.h"

#include <algorithm>
#include <format>

namespace kprof::gui::timeline
{
namespace
{
constexpr size_t kStackLines = 3;

void fact(const char* label, std::string_view value)
{
    const float x = ImGui::GetCursorPosX(), column = x + px(96);
    mutedText(label);
    ImGui::SameLine(std::max(column, x + ImGui::CalcTextSize(label).x + px(10)));
    ImGui::PushTextWrapPos(column + px(400));
    text(value);
    ImGui::PopTextWrapPos();
}

std::string bytesText(uint32_t bytes)
{
    if (bytes >= 1 << 20) return std::format("{:.1f} MB", bytes / 1048576.0);
    return bytes >= 1024 ? std::format("{:.1f} KB", bytes / 1024.0) : std::format("{} bytes", bytes);
}

// Where in the code a thread was waiting. The first functions are always the same kernel ones that put
// it to sleep, so it starts where the program called into the system.
void waitedIn(const TooltipContext& c, int32_t stack)
{
    if (stack < 0 || (size_t)stack >= c.trace.stacks.size()) return;
    const std::vector<Frame>& frames = c.trace.stacks[(size_t)stack];
    auto isPlumbing = [&](Frame frame) {
        const std::string& name = c.names.name(frame);
        for (std::string_view module : { "ntoskrnl.exe!", "ntkrnlmp.exe!", "ntdll.dll!", "KERNELBASE.dll!", "KernelBase.dll!", "kernelbase.dll!", "win32u.dll!", "kernel32.dll!", "KERNEL32.DLL!", "?!" })
            if (name.starts_with(module)) return true;
        return false;
    };
    auto first = std::ranges::find_if_not(frames, isPlumbing);
    if (first == frames.end()) first = frames.begin();
    std::string lines;
    std::string_view last;
    size_t shown = 0;
    for (; first != frames.end() && shown < kStackLines; ++first)
    {
        const std::string& name = c.names.name(*first);
        if (name == last) continue;         // without symbols, all the functions of a module have the same name
        last = name;
        lines += (lines.empty() ? "" : "\n") + name;
        ++shown;
    }
    if (!lines.empty()) fact("In", lines);
}

std::string wakerText(const TooltipContext& c, const Wake& wake)
{
    if (wake.interrupt < c.trace.interrupts.size())
    {
        const Interrupt& interrupt = c.trace.interrupts[wake.interrupt];
        return std::format("{} {} on CPU {}", interrupt.isr ? "ISR" : "DPC", c.names.name(interrupt.routine), wake.cpu);
    }
    if (wake.waker < c.trace.threads.size()) return std::format("{}, on CPU {}", threadTitle(c.trace, wake.waker), wake.cpu);
    return "the kernel (a timer) or something not recorded";
}

// What was running on the CPU at that time.
std::string occupantText(const TooltipContext& c, uint32_t cpu, int64_t time)
{
    if (cpu >= c.lanes.cpus.size()) return {};
    auto there = c.lanes.cpus[cpu].at(time);
    return there ? threadTitle(c.trace, c.trace.schedule.runs[there->item].thread) : "idle";
}

// Who got the CPU when the thread of that run left it: "audiodg (12), audiodg.exe, with priority 15". Empty if not known.
std::string takerText(const Trace& trace, uint32_t run)
{
    const uint32_t taker = takerOf(trace, run);
    if (taker == kNoIndex) return {};
    const auto priority = priorityOf(trace, taker);
    return threadTitle(trace, trace.schedule.runs[taker].thread) + (priority ? std::format(", with priority {}", *priority) : "");
}

void describeEnd(const TooltipContext& c, uint32_t index)
{
    const Run& run = c.trace.schedule.runs[index];
    switch (run.end)
    {
    case RunEnd::Waiting: fact("Then", "waited for " + std::string(waitText(run.waitReason))); break;
    case RunEnd::Terminated: fact("Then", "the thread ended"); break;
    case RunEnd::Preempted:
    {
        const std::string taker = takerText(c.trace, index);
        fact("Then", taker.empty() ? "had to leave the CPU" : "lost the CPU to " + taker);
        break;
    }
    case RunEnd::Yielded: fact("Then", "offered its CPU to other threads, as a loop that waits does"); break;
    case RunEnd::Unknown: return;
    }
    if (run.end != RunEnd::Waiting) return;
    if (uint32_t next = nextRun(c.trace, index); next != kNoIndex) waitedIn(c, c.trace.schedule.runs[next].stack);
}
}

std::string processName(const Trace& trace, uint32_t process)
{
    return process < trace.processes.size() ? processLabel(trace.processes[process]) : std::string("Unknown process");
}

std::string processTitle(const Trace& trace, uint32_t process)
{
    return process < trace.processes.size() ? processLabelWithPid(trace.processes[process]) : std::string("Unknown process");
}

std::string threadName(const Trace& trace, uint32_t thread)
{
    if (thread >= trace.threads.size() || trace.threads[thread].tid == UINT32_MAX) return "Unknown thread";
    const Thread& t = trace.threads[thread];
    return (t.name.empty() ? "Thread " : "") + threadLabel(trace, thread);
}

std::string threadTitle(const Trace& trace, uint32_t thread)
{
    if (thread >= trace.threads.size() || trace.threads[thread].tid == UINT32_MAX) return "Unknown thread";
    const Thread& t = trace.threads[thread];
    if (!t.tid) return "Idle";
    if (isDriverWork(trace, thread)) return std::format("Driver work ({})", t.name.empty() ? "DPCs" : t.name);
    return (t.name.empty() ? "Thread " + threadLabel(trace, thread) : std::format("{} ({})", t.name, t.tid)) + ", " + processName(trace, t.process);
}

// Values of KWAIT_REASON. The ones that mean the same to a user share a text.
std::string_view waitText(uint8_t reason)
{
    switch (reason)
    {
    case 1: case 8: return "free memory";
    case 2: case 9: case 18: case 19: case 39: return "memory to be read from disk";
    case 3: case 10: return "kernel memory";
    case 4: case 11: return "a timer (it was sleeping)";
    case 5: case 12: return "someone to resume it (suspended)";
    case 6: case 13: return "an event or a lock";
    case 15: return "new work to arrive in its queue";
    case 16: return "a request from another process";
    case 17: return "a reply from another process";
    case 21: case 37: return "a lock or a condition variable";
    case 24: return "its CPU quota";
    case 27: case 28: case 29: case 34: case 35: return "a kernel lock";
    case 30: case 31: case 32: case 33: case 38: return "a CPU";
    case 40: return "disk requests to finish";
    default: return "the kernel or a driver";
    }
}

namespace
{
std::string ofFile(const Trace& trace, uint32_t io)
{
    const std::string name = io < trace.schedule.io.size() ? fileName(trace, trace.schedule.io[io].file) : "";
    return name.empty() ? name : ": " + name;
}

void fileFacts(const Trace& trace, const IoOperation& io)
{
    if (io.file < trace.files.size())
    {
        fact("File", fileTitle(trace, io.file));
        fact("Path", narrow(trace.files[io.file]));
    }
    if (io.disk != kNoIndex) fact("Disk", diskTitle(trace, io.disk));
}

std::string_view ioTitle(IoKind kind)
{
    switch (kind)
    {
    case IoKind::Read:      return "Disk read";
    case IoKind::Write:     return "Disk write";
    case IoKind::HardFault: return "Memory read from the disk (hard page fault)";
    case IoKind::Flush:     return "Order to store everything on the disk";
    }
    return "";
}
}

std::string rangeText(const Trace& trace, TimeRange range)
{
    return std::format("{:.6f}–{:.6f} s", trace.ms(range.t0 - trace.start) / 1000, trace.ms(range.t1 - trace.start) / 1000);
}

std::string segmentText(const Trace& trace, const ChainSegment& s, FrameNamer& names, bool ownThread)
{
    // The thread is only named if it is not the presenting one.
    const std::string who = ownThread ? std::string() : threadName(trace, s.thread) + ": ";
    auto finish = [&](std::string what) {
        if (ownThread && !what.empty()) what[0] = (char)toupper(what[0]);
        return who + what;
    };
    switch (s.kind)
    {
    case SegmentKind::Running: return finish("running");
    case SegmentKind::Interrupt: return s.interrupt < trace.interrupts.size() ? names.name(trace.interrupts[s.interrupt].routine) : finish("interrupt");
    case SegmentKind::Ready:
        if (s.yielded) return finish("waiting in a loop");
        if (s.occupant >= trace.threads.size()) return finish("ready, without a CPU");
        if (!trace.threads[s.occupant].tid) return finish("ready, its CPU idle");
        if (isDriverWork(trace, s.occupant)) return finish("ready, CPU taken by driver work");
        return finish("ready, CPU taken by " + (trace.threads[s.occupant].name.empty() ? "" : trace.threads[s.occupant].name + " of ") + processName(trace, trace.threads[s.occupant].process));
    case SegmentKind::Disk: return finish("disk" + ofFile(trace, s.io));
    case SegmentKind::FileCall: return finish(s.call < trace.fileCalls.size() ? std::string(callText(trace.fileCalls[s.call].kind)) + " " + fileTitle(trace, trace.fileCalls[s.call].file) : "waiting for a file");
    case SegmentKind::HardFault: return finish("memory read from the disk" + ofFile(trace, s.io));
    case SegmentKind::Gpu: return finish("waiting for the GPU");
    case SegmentKind::VideoMemory: return finish("waiting for video memory");
    case SegmentKind::Timer: return finish("sleeping");
    case SegmentKind::Vsync: return finish("waiting for the screen refresh");
    case SegmentKind::Unknown: break;
    }
    return finish("waiting, unknown reason");
}

namespace
{
size_t positionInThread(const Trace& trace, uint32_t run)
{
    auto own = trace.schedule.ofThread(trace.schedule.runs[run].thread);
    auto at = std::ranges::lower_bound(own, trace.schedule.runs[run].t0, {}, [&](uint32_t r) { return trace.schedule.runs[r].t0; });
    while (at != own.end() && *at != run && trace.schedule.runs[*at].t0 == trace.schedule.runs[run].t0) ++at;
    return at != own.end() && *at == run ? (size_t)(at - own.begin()) : SIZE_MAX;
}
}

uint32_t previousRun(const Trace& trace, uint32_t run)
{
    const size_t at = positionInThread(trace, run);
    return at == SIZE_MAX || at == 0 ? kNoIndex : trace.schedule.ofThread(trace.schedule.runs[run].thread)[at - 1];
}

uint32_t nextRun(const Trace& trace, uint32_t run)
{
    auto own = trace.schedule.ofThread(trace.schedule.runs[run].thread);
    const size_t at = positionInThread(trace, run);
    return at == SIZE_MAX || at + 1 >= own.size() ? kNoIndex : own[at + 1];
}

void describeRun(const TooltipContext& c, uint32_t index)
{
    const Trace& trace = c.trace;
    const Run& run = trace.schedule.runs[index];
    heading(threadTitle(trace, run.thread));
    fact("Running", std::format("{} on CPU {}", formatDuration(trace, run.t1 - run.t0), run.cpu));
    if (const std::string what = cpuText(trace, run.cpu); !what.empty()) fact("Kind of CPU", what);
    if (run.cpu < c.lanes.processor.cpus.size())
        if (const auto speed = c.lanes.processor.cpus[run.cpu].at(run.t0)) fact("CPU speed", std::format("{}, on average around then", speedText(trace, run.cpu, *speed)));
    if (const auto priority = priorityOf(trace, index)) fact("Priority", std::to_string(*priority));
    fact("From", formatTime(trace, run.t0));
    if (run.wake < trace.schedule.wakes.size())
    {
        const Wake& wake = trace.schedule.wakes[run.wake];
        fact("Woken by", wakerText(c, wake));
        fact("Ready for", formatDuration(trace, std::max<int64_t>(0, run.t0 - wake.time)) + " until it got a CPU");
        if (const uint32_t state = idleStateBefore(trace, index)) fact("The CPU was", idleStateText(state) + ": the deeper, the longer it takes to start");
    }
    else if (uint32_t previous = previousRun(trace, index); previous != kNoIndex && leftReady(trace.schedule.runs[previous].end))
        fact("Ready for", formatDuration(trace, run.t0 - trace.schedule.runs[previous].t1) + (trace.schedule.runs[previous].end == RunEnd::Yielded ? ", after offering its CPU" : ", after losing the CPU"));
    describeEnd(c, index);
}

void describeGap(const TooltipContext& c, const LaneInterval& gap, int64_t time)
{
    const Trace& trace = c.trace;
    const Run& next = trace.schedule.runs[gap.item];
    const bool ends = next.t0 >= gap.t1;            // false after the last run: then there is no next run, and `next` is that last one
    const uint32_t before = ends ? previousRun(trace, gap.item) : gap.item;
    heading(threadTitle(trace, next.thread));
    const std::string length = formatDuration(trace, gap.t1 - gap.t0);
    if (gap.state == LaneState::Ready)
    {
        fact("Ready for", length + ", without getting a CPU");
        if (std::string occupant = occupantText(c, next.cpu, time); !occupant.empty()) fact(std::format("CPU {}", next.cpu).c_str(), occupant);
        if (const auto priority = priorityOf(trace, gap.item)) fact("Priority", std::to_string(*priority));
        if (ends && next.wake < trace.schedule.wakes.size()) fact("Woken by", wakerText(c, trace.schedule.wakes[next.wake]));
        else if (before != kNoIndex && trace.schedule.runs[before].end == RunEnd::Preempted)
        {
            const std::string taker = takerText(trace, before);
            fact("Because", taker.empty() ? "it had to leave its CPU" : std::format("CPU {} went to {}", trace.schedule.runs[before].cpu, taker));
        }
        else if (before != kNoIndex && trace.schedule.runs[before].end == RunEnd::Yielded) fact("Because", "it offered its CPU to other threads");
        return;
    }
    if (before != kNoIndex && trace.schedule.runs[before].end == RunEnd::Waiting) fact("Waited", length + " for " + std::string(waitText(trace.schedule.runs[before].waitReason)));
    else fact("Waited", length + "; how it stopped is not recorded");
    if (!ends) return;
    waitedIn(c, next.stack);
    if (next.wake < trace.schedule.wakes.size()) fact("Woken by", wakerText(c, trace.schedule.wakes[next.wake]));
}

void describePriorities(const Trace& trace, uint32_t thread)
{
    for (const std::string& line : prioritiesSetText(trace, thread)) text(line);
}

void describeInterrupt(const TooltipContext& c, uint32_t index)
{
    const Trace& trace = c.trace;
    const Interrupt& interrupt = trace.interrupts[index];
    heading(c.names.name(interrupt.routine));
    fact(interrupt.isr ? "ISR" : "DPC", std::format("{} on CPU {}", formatDuration(trace, interrupt.t1 - interrupt.t0), interrupt.cpu));
    if (interrupt.nested > 0) fact("Of which", formatDuration(trace, interrupt.nested) + " in other interrupts nested inside");
    fact("From", formatTime(trace, interrupt.t0));
    if (std::string stopped = occupantText(c, interrupt.cpu, interrupt.t0); !stopped.empty()) fact("Held up", stopped);
}

void describePacket(const TooltipContext& c, uint32_t index)
{
    const Trace& trace = c.trace;
    const GpuPacket& packet = trace.graphics.packets[index];
    heading(processTitle(trace, packet.process));
    fact("GPU engine", trace.graphics.engines[packet.engine].name);
    fact("Took", formatDuration(trace, packet.t1 - packet.t0) + (packet.estimated ? " at most: the start is estimated" : ""));
    if (packet.queued && packet.t0 >= packet.queued) fact("In queue", formatDuration(trace, packet.t0 - packet.queued) + " before starting");
    fact("From", formatTime(trace, packet.t0));
}

void describeIo(const TooltipContext& c, uint32_t index)
{
    const Trace& trace = c.trace;
    const IoOperation& io = trace.schedule.io[index];
    heading(ioTitle(io.kind));
    fileFacts(trace, io);
    fact("Took", formatDuration(trace, io.t1 - io.t0));
    if (io.kind != IoKind::Flush) fact("Size", bytesText(io.bytes));
    fact("From", formatTime(trace, io.t0));
    if (io.thread < trace.threads.size()) fact("Asked by", threadTitle(trace, io.thread));
}

void describeBurst(const TooltipContext& c, const TrafficBurst& burst, bool several)
{
    const Trace& trace = c.trace;
    heading("Receiving from the network");
    fact(several ? "Most of it" : "Program", processTitle(trace, burst.process));
    fact("Received", sizeText(burst.bytes));
    fact("On average", rateText((double)burst.bytes / std::max(trace.ms(burst.t1 - burst.t0) / 1000, 0.001)));
    fact("Lasted", formatDuration(trace, burst.t1 - burst.t0));
    ImGui::Spacing();
    mutedText("Something arrived at least every tenth of a second.");
}

void describeSoundCut(const TooltipContext& c, const AudioGap& gap)
{
    const Trace& trace = c.trace;
    const bool windows = gap.kind == AudioGapKind::MixerLate;
    heading("The sound was cut");
    fact("Whose", windows ? "all the programs" : gap.process < trace.processes.size() ? processTitle(trace, gap.process) : "a program that Windows does not name");
    fact(windows ? "Late" : "Empty", cutLengthText(trace, gap));
    ImGui::Spacing();
    mutedText(windows ? "Windows did not mix the sound in time and the speakers ran out of it. What is heard is shorter."
        : "Windows went to get more sound and the program had not given it yet. It is heard a moment later.");
}

void describePipeline(const TooltipContext& c, const PipelineBuild& build, uint32_t count)
{
    const Trace& trace = c.trace;
    heading(std::string(pipelineCallText(build.call)));
    if (count > 1) fact("Here", std::format("{} of them: this is the longest", count));
    fact("Took", formatDuration(trace, build.t1 - build.t0));
    fact("From", formatTime(trace, build.t0));
    if (build.thread < trace.threads.size()) fact("Asked by", threadTitle(trace, build.thread));
    ImGui::Spacing();
    mutedText("Direct3D 12 does not return until the driver has the shaders. " + cacheText(build));
}

void describeMemory(const TooltipContext& c, int64_t time)
{
    const Trace& trace = c.trace;
    const auto next = std::ranges::upper_bound(trace.system.memory, time, {}, &MemoryReading::time);
    if (next == trace.system.memory.begin()) return;
    const MemoryReading& reading = *std::prev(next);
    heading("Memory of the whole PC");
    fact("In use", std::format("{} of {}", sizeText(c.lanes.memory.at(time).value_or(0)), sizeText(c.lanes.totalMemory)));
    fact("Available", sizeText(reading.available) + (reading.available < lowMemory(trace) ? ": hardly anything left" : ""));
    fact("Promised", sizeText(reading.commit) + " to all the programs, in memory or in the page file");
    fact("To write", sizeText(reading.modified) + " that must go to the disk before it can be used again");
}

void describeProgramMemory(const TooltipContext& c, const ProcessLanes& lanes, int64_t time)
{
    auto size = [&](const StepSeries& values) { return sizeText(values.at(time).value_or(0)); };
    heading("Memory of " + processTitle(c.trace, lanes.process));
    fact("In memory", size(lanes.memory.inRam));
    fact("Only its own", size(lanes.memory.own) + " of it, not shared with others");
    fact("Promised", size(lanes.memory.promised) + ", in memory or in the page file");
}

void describeVideoMemory(const TooltipContext& c, uint32_t process, const VideoMemorySeries& card, int64_t time)
{
    const uint64_t used = card.used.at(time).value_or(0), moved = card.movedOut.at(time).value_or(0);
    heading("Video memory of " + processTitle(c.trace, process));
    fact("In use", sizeText(used));
    if (const auto budget = card.budget.at(time)) fact("Limit", std::format("{}, what Windows lets it use{}", sizeText(*budget), used > *budget ? ". It is over it" : ""));
    if (moved) fact("Moved out", sizeText(moved) + " did not fit and went to normal memory, which is much slower");
}

void describeProcessor(const TooltipContext& c, int64_t time)
{
    const ProcessorSeries& processor = c.lanes.processor;
    heading("Processor");
    if (const auto average = processor.speed.at(time))
    {
        fact("Speed", std::format("{}, the average of all the CPUs", speedText(c.trace, *average)));
        if (const std::string each = speedRangeText(c.trace, processor, time); !each.empty()) fact("By CPU", each);
        if (speedText(c.trace, 100) != "100%") fact("Normal", speedText(c.trace, 100));
    }
    const auto limit = std::ranges::upper_bound(processor.limits, time, {}, &LimitSpan::t1);
    if (limit != processor.limits.end() && limit->t0 <= time)
        fact("Limited", std::format("{} of {} CPUs, down to {}% of the normal speed, {}", limit->cpus, c.trace.cpus, limit->percent, limit->reason == SystemTrouble::Heat ? "to cool down" : "by the firmware of the PC"));
    if (const auto parked = processor.parked.at(time)) fact("Set aside", *parked ? std::format("{} of {} CPUs, to save power (parked)", *parked, c.trace.cpus) : "no CPU");
}

void describeCard(const Trace& trace, const GpuCard& card, int64_t time)
{
    const GraphicsAdapter* named = cardNamed(trace, card.adapter);
    heading(named ? named->name : "Graphics card");
    if (const auto core = card.core.at(time)) fact("Speed", std::format("{}; it can go up to {}", mhzText(*core), mhzText(card.mostCore)));
    if (card.usual) fact("Usual", mhzText(*card.usual) + ", while it is busy");
    if (const auto memory = card.memory.at(time)) fact("Its memory", mhzText(*memory));
    if (const auto use = card.use.at(time)) fact("Working", std::format("{}% of the time around then", *use));
    if (const auto power = card.power.at(time)) fact("Power", std::format("{}% of what it is made for", *power));
}

void describeFrame(const TooltipContext& c, const FrameWindow& window, const SlowFrame* explanation)
{
    const Trace& trace = c.trace;
    const GameFrame& frame = trace.graphics.frames[window.frame];
    const int64_t length = window.t1 - window.t0;
    heading(std::format("Frame {} · {}", formatCount(window.frame), formatDuration(trace, length)));
    mutedText(processTitle(trace, frame.process));
    switch (window.verdict)
    {
    case FrameVerdict::Slow:
        fact("Verdict", std::format("Slow: {} over the {} usual around it", formatDuration(trace, length - window.median), formatDuration(trace, window.median)));
        break;
    case FrameVerdict::Normal: fact("Verdict", std::format("Normal: {} is usual around it", formatDuration(trace, window.median))); break;
    case FrameVerdict::Pause: fact("Verdict", "Pause: too long to be a stutter (loading, a menu, a hidden window…)"); break;
    case FrameVerdict::Idle: fact("Verdict", "Not a stutter: this program only draws when something changes"); break;
    case FrameVerdict::Away: fact("Verdict", "Not counted: another program was in front of the game"); break;
    case FrameVerdict::NotJudged: fact("Verdict", "Not judged: there are too few frames around it"); break;
    }
    if (explanation && explanation->category == CauseCategory::Unknown) fact("Main cause", noCauseTitle(*explanation));
    else if (explanation && !explanation->causes.empty())
    {
        const FrameCause& cause = explanation->causes[0];
        fact("Main cause", std::format("{}, {}", causeTitle(cause.category, cause.what), formatDuration(trace, cause.excess)));
        if (std::string who = culpritText(trace, cause.process, cause.thread, cause.routine, cause.category, c.names); !who.empty()) fact("Who or what", who);
        if (!explanation->conclusive()) fact("Doubts", doubtsText(explanation->doubts));
    }
    fact("Presented by", threadName(trace, frame.thread));
    fact("Mode", modeText(frame.mode));
    if (frame.gpuBusy) fact("GPU", (frame.gpuEstimated ? "up to " : "") + formatDuration(trace, frame.gpuBusy) + " of work");
    if (frame.dropped) fact("On screen", "never: it was dropped");
    else if (frame.shown > frame.presentStart) fact("On screen", formatDuration(trace, frame.shown - frame.presentStart) + " after presenting");
}

void describeSegment(const TooltipContext& c, const ChainSegment& s, bool culprit)
{
    const Trace& trace = c.trace;
    heading(segmentText(trace, s, c.names, false));
    fact("For", formatDuration(trace, s.t1 - s.t0));
    fact("Thread", threadTitle(trace, s.thread));
    if (s.kind == SegmentKind::Ready && s.occupant < trace.threads.size()) fact(s.yielded ? "CPU used by" : "CPU taken by", threadTitle(trace, s.occupant));
    if (s.io < trace.schedule.io.size())
    {
        const IoOperation& io = trace.schedule.io[s.io];
        fileFacts(trace, io);
        fact("Operation", (io.kind == IoKind::Flush ? std::string("order to store everything") : bytesText(io.bytes) + (io.kind == IoKind::Write ? " written" : " read")) + ", " + formatDuration(trace, io.t1 - io.t0));
    }
    if (s.packet < trace.graphics.packets.size()) fact("GPU work of", processTitle(trace, trace.graphics.packets[s.packet].process));
    if (s.memoryWait < trace.graphics.memoryWaits.size() && trace.graphics.memoryWaits[s.memoryWait].bytes) fact("Asked for", sizeText(trace.graphics.memoryWaits[s.memoryWait].bytes));
    if (s.kind != SegmentKind::Running && s.kind != SegmentKind::Ready && s.kind != SegmentKind::Interrupt && s.wake < trace.schedule.wakes.size())
        fact("Woken by", wakerText(c, trace.schedule.wakes[s.wake]));
    if (culprit) coloredText(palette().critical, "▲ This is what made the frame slow");
}

void describeGroup(const TooltipContext& c, const LaneSpan& span, Content content)
{
    const Trace& trace = c.trace;
    static constexpr const char* kNames[] = { "runs", "interrupts", "GPU packets", "operations", "frames" };
    heading(std::format("{} {} in {}", formatCount(span.count), content == Content::Runs && span.ready ? "changes" : kNames[(size_t)content], formatDuration(trace, span.t1 - span.t0)));
    if (content != Content::Frames)
    {
        fact("Active", std::format("{} ({})", formatDuration(trace, span.active), formatPercent((double)span.active, (double)(span.t1 - span.t0))));
        if (span.ready) fact("Ready", formatDuration(trace, span.ready) + ", without getting a CPU");
    }
    ImGui::Spacing();
    mutedText(content == Content::Frames ? "The slowest:" : "The longest:");
}
}

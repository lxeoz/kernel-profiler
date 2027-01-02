#include "gui/views/timeline_data.h"
#include "analysis/audio_use.h"
#include "analysis/program_choice.h"
#include "base/text.h"

#include <algorithm>
#include <unordered_map>

namespace kprof::gui::timeline
{
namespace
{
constexpr size_t kColoredProcesses = 3;         // more hues would be hard to tell apart
constexpr double kQuietShare = 0.0001;          // share of the capture; a thread with less CPU time starts folded
constexpr size_t kMostRelevant = 24;

int64_t percentile(std::vector<int64_t> values, double p)
{
    if (values.empty()) return 0;
    auto at = values.begin() + (ptrdiff_t)(p * (double)(values.size() - 1));
    std::ranges::nth_element(values, at);
    return *at;
}

FrameStrip makeStrip(const FrameSequence& sequence)
{
    FrameStrip strip{ .process = sequence.process };
    std::vector<LaneInterval> intervals;
    std::vector<int64_t> lengths;
    int64_t slowest = 0;
    for (const FrameWindow& window : sequence.frames)
    {
        if (window.t1 <= window.t0) continue;
        const uint32_t position = (uint32_t)strip.windows.size();
        intervals.push_back({ window.t0, window.t1, position });
        if (window.verdict == FrameVerdict::Slow) strip.slow.push_back(position);
        if (!isLeftOut(window.verdict))
        {
            lengths.push_back(window.t1 - window.t0);
            slowest = std::max(slowest, lengths.back());
        }
        strip.windows.push_back(window);
    }
    strip.lane = LaneIndex(std::move(intervals));
    strip.typical = percentile(std::move(lengths), 0.5);
    // A typical frame has at least a fifth of the height. Frames that do not fit are cut and marked.
    strip.ceiling = std::max<int64_t>(1, std::clamp(slowest + slowest / 12, strip.typical * 2, strip.typical * 5));
    return strip;
}

void buildFrames(const Trace& trace, SystemLanes& lanes)
{
    // The game first and the desktop last.
    const ProgramChoice choice = choosePrograms(trace);
    auto place = [&](const FrameStrip& s) { return std::ranges::find(choice.programs, s.process, &ProgramFrames::process) - choice.programs.begin(); };
    for (const FrameSequence& sequence : judgeFrames(trace, { .programs = &choice }))
        if (FrameStrip strip = makeStrip(sequence); !strip.windows.empty()) lanes.strips.push_back(std::move(strip));
    std::ranges::stable_sort(lanes.strips, [&](const FrameStrip& a, const FrameStrip& b) {
        return std::pair(place(a), b.windows.size()) < std::pair(place(b), a.windows.size());
    });
    lanes.places.resize(trace.graphics.frames.size());
    for (uint32_t i = 0; i < lanes.strips.size(); ++i)
        for (uint32_t k = 0; k < lanes.strips[i].windows.size(); ++k) lanes.places[lanes.strips[i].windows[k].frame] = { i, k };
    if (choice.game()) lanes.mainProcess = choice.game()->process;
}

void buildStorage(const Trace& trace, SystemLanes& lanes)
{
    std::vector<LaneInterval> disk, faults;
    for (uint32_t i = 0; i < trace.schedule.io.size(); ++i)
    {
        const IoOperation& io = trace.schedule.io[i];
        if (io.t1 > io.t0) (io.kind == IoKind::HardFault ? faults : disk).push_back({ io.t0, io.t1, i });
    }
    lanes.disk = LaneIndex(std::move(disk));
    lanes.faults = LaneIndex(std::move(faults));
}

void buildLoad(const Trace& trace, SystemLanes& lanes)
{
    const double bucket = (double)(trace.end - trace.start) / kLoadBuckets;
    if (bucket <= 0 || lanes.cpus.empty()) return;
    for (size_t i = 0; i < kLoadBuckets; ++i)
    {
        const TickRange range{ trace.start + (int64_t)(bucket * (double)i), trace.start + (int64_t)(bucket * (double)(i + 1)) };
        int64_t busy = 0;
        for (const LaneIndex& cpu : lanes.cpus) busy += cpu.stats(range).active;
        lanes.load[i] = (float)std::min(1.0, (double)busy / (bucket * (double)lanes.cpus.size()));
    }
}

void buildSystem(const Trace& trace, SystemLanes& lanes)
{
    lanes.memory = memoryInUse(trace);
    lanes.totalMemory = totalMemory(trace);
    if (!lanes.memory.empty()) lanes.memoryLimit = StepSeries({ { trace.start, lanes.totalMemory - std::min(lanes.totalMemory, lowMemory(trace)) } }, trace.end);
    lanes.processor = processorSeries(trace);
    std::vector<LaneInterval> limits;
    for (const LimitSpan& span : lanes.processor.limits) limits.push_back({ span.t0, span.t1, (uint32_t)limits.size() });
    lanes.limits = LaneIndex(std::move(limits));

    lanes.cards = gpuCards(trace);
    // If there are several cards, the idle ones are left out, because they only take up space.
    if (lanes.cards.size() > 1) std::erase_if(lanes.cards, [](const GpuCard& card) { return !card.use.empty() && !card.use.extremes().most; });
}

void buildSound(const Trace& trace, SystemLanes& lanes)
{
    std::vector<LaneInterval> cuts;
    for (uint32_t i = 0; i < trace.audio.gaps.size(); ++i)
        if (const AudioGap& gap = trace.audio.gaps[i]; isSoundCut(trace, gap)) cuts.push_back({ gap.t0, gap.t1, i });
    lanes.sound = !trace.audio.streams.empty();
    lanes.cuts = LaneIndex(std::move(cuts));
}

LaneIndex burstLane(const std::vector<TrafficBurst>& bursts)
{
    std::vector<LaneInterval> intervals;
    for (const TrafficBurst& burst : bursts) intervals.push_back({ burst.t0, burst.t1, (uint32_t)intervals.size() });
    return LaneIndex(std::move(intervals));
}

using PipelinesByThread = std::unordered_map<uint32_t, std::vector<LaneInterval>>;
PipelinesByThread pipelinesByThread(const Trace& trace)
{
    PipelinesByThread found;
    const std::vector<PipelineBuild>& builds = trace.pipelines.builds;
    for (uint32_t i = 0; i < builds.size(); ++i) found[builds[i].thread].push_back({ builds[i].t0, builds[i].t1, i });
    return found;
}
LaneIndex pipelineLane(const PipelinesByThread& pipelines, uint32_t thread)
{
    const auto found = pipelines.find(thread);
    return found == pipelines.end() ? LaneIndex() : LaneIndex(found->second);
}

bool presents(const Trace& trace, uint32_t thread)
{
    return std::ranges::any_of(trace.graphics.frames, [&](const GameFrame& f) { return f.thread == thread; });
}
}

size_t framesIn(const FrameStrip& strip, TimeRange range)
{
    const auto first = std::ranges::lower_bound(strip.windows, range.t0, {}, &FrameWindow::t1);
    return (size_t)(std::ranges::lower_bound(first, strip.windows.end(), range.t1, {}, &FrameWindow::t1) - first);
}

SystemLanes buildSystemLanes(const AnalysisContext& context, std::stop_token stop)
{
    const Trace& trace = context.trace();
    SystemLanes lanes;
    buildFrames(trace, lanes);
    const auto& busiest = context.usage().processes;
    if (lanes.mainProcess == kNoIndex && !busiest.empty()) lanes.mainProcess = busiest[0].process;

    // Assigned by CPU time over the whole capture, so that each process always has the same color.
    lanes.slots.assign(trace.processes.size(), kNoSlot);
    size_t next = 0;
    auto assign = [&](uint32_t process) { if (process < lanes.slots.size() && lanes.slots[process] == kNoSlot && next < kColoredProcesses) lanes.slots[process] = (uint8_t)next++; };
    assign(lanes.mainProcess);
    for (const ProcessUsage& usage : busiest) assign(usage.process);

    lanes.events = pcEvents(trace, nullptr);
    if (stop.stop_requested()) return lanes;
    lanes.interrupts = interruptLanes(trace);
    lanes.engines = gpuLanes(trace);
    buildStorage(trace, lanes);
    buildSystem(trace, lanes);
    buildSound(trace, lanes);
    for (uint32_t cpu = 0; cpu < trace.cpus && !stop.stop_requested(); ++cpu) lanes.cpus.push_back(cpuLane(trace, cpu));
    lanes.interrupts.resize(std::max<size_t>(lanes.interrupts.size(), trace.cpus));
    if (!stop.stop_requested()) buildLoad(trace, lanes);
    return lanes;
}

ProcessLanes buildProcessLanes(const AnalysisContext& context, uint32_t process, std::stop_token stop)
{
    const Trace& trace = context.trace();
    ProcessLanes lanes{ .process = process };
    std::vector<uint32_t> threads;
    for (uint32_t i = 0; i < trace.threads.size(); ++i)
        if (trace.threads[i].process == process && !trace.schedule.ofThread(i).empty()) threads.push_back(i);

    std::vector<uint32_t> presented(trace.threads.size());
    for (const GameFrame& frame : trace.graphics.frames)
        if (frame.thread < presented.size()) ++presented[frame.thread];
    std::ranges::stable_sort(threads, [&](uint32_t a, uint32_t b) {
        return presented[a] != presented[b] ? presented[a] > presented[b] : trace.threads[a].running > trace.threads[b].running;
    });

    const PipelinesByThread pipelines = pipelinesByThread(trace);
    const int64_t quiet = (int64_t)((double)(trace.end - trace.start) * kQuietShare);
    for (uint32_t thread : threads)
    {
        if (stop.stop_requested()) break;
        if (presented[thread] || (trace.threads[thread].running >= quiet && lanes.threads.size() < kMostRelevant)) lanes.relevant = lanes.threads.size() + 1;
        lanes.threads.push_back({ thread, threadLane(trace, thread), presented[thread] > 0, pipelineLane(pipelines, thread) });
    }
    // Folding one or two lanes saves no space.
    if (lanes.threads.size() - lanes.relevant <= 2) lanes.relevant = lanes.threads.size();
    lanes.received = receivedBy(trace, process);
    lanes.othersReceived = receivedByOthers(trace, process);
    lanes.memory = programMemory(trace, process);
    lanes.video = videoMemory(trace, process);
    lanes.receivedLane = burstLane(lanes.received);
    lanes.othersReceivedLane = burstLane(lanes.othersReceived);
    return lanes;
}

std::vector<ThreadLane> buildThreadLanes(const AnalysisContext& context, const std::vector<uint32_t>& threads, std::stop_token stop)
{
    std::vector<ThreadLane> lanes;
    const PipelinesByThread pipelines = pipelinesByThread(context.trace());
    for (uint32_t thread : threads)
    {
        if (stop.stop_requested()) break;
        lanes.push_back({ thread, threadLane(context.trace(), thread), presents(context.trace(), thread), pipelineLane(pipelines, thread) });
    }
    return lanes;
}
}

#include "analysis/frame_blame.h"
#include "analysis/pipeline_use.h"
#include "analysis/program_choice.h"
#include "analysis/window_focus.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>

namespace kprof
{
namespace
{
constexpr uint32_t kMinReferences = 5;
constexpr int64_t kWorthTelling = 20;       // a part of the delay smaller than one in this many is ignored
// A thread that runs for this many sampling intervals gets nearly all its samples. In about a
// thousand such runs of real captures, none got less than three quarters.
constexpr double kSampledIntervals = 5, kMinSampled = 0.5;
constexpr double kMinGrowthMs = 0.25;       // a smaller growth cannot make a frame miss its turn

int64_t ticksOf(const Trace& trace, double ms) { return (int64_t)(ms * (double)trace.frequency / 1000); }

// ---- Detection -------------------------------------------------------------

int64_t medianOf(std::span<const int64_t> values)
{
    std::vector<int64_t> copy(values.begin(), values.end());
    const auto middle = copy.begin() + (copy.size() - 1) / 2;       // with two equally common paces, the fast one is the usual one
    std::ranges::nth_element(copy, middle);
    return *middle;
}

// When the game changes scene, the centered median mixes two paces and would mark the first frames of
// the new one as slow. A stutter also stands out from what came before and from what came after
// separately, so the largest of the three medians is used. A side with few frames does not count.
//
// Each side covers at least sideTicks. With a fixed number of frames, a second at 15 fps in a game at
// 200 would look like a change of scene, and its own frames would become the usual ones.
int64_t localMedian(std::span<const int64_t> durations, size_t i, int64_t sideTicks, const FrameBlameOptions& options)
{
    constexpr size_t kMostPerSide = 500;
    size_t left = 0, right = 0;
    for (int64_t time = 0; left < i && time < sideTicks; ++left) time += durations[i - left - 1];
    for (int64_t time = 0; i + right + 1 < durations.size() && time < sideTicks; ++right) time += durations[i + right + 1];
    size_t side = options.medianFrames / 2;
    // Close to the start or the end of the group there is no way to tell a new pace from a slow spell.
    if (i >= options.minNeighbours && durations.size() - i - 1 >= options.minNeighbours) side = std::max(side, std::min(std::max(left, right), kMostPerSide));
    const size_t count = std::min(std::max<size_t>(2 * side, 1), durations.size());
    const size_t first = std::min(i > side ? i - side : 0, durations.size() - count);
    int64_t usual = medianOf(durations.subspan(first, count));

    const size_t before = std::min(i, side), after = std::min(durations.size() - i - 1, side);
    if (before && before >= options.minNeighbours) usual = std::max(usual, medianOf(durations.subspan(i - before, before)));
    if (after && after >= options.minNeighbours) usual = std::max(usual, medianOf(durations.subspan(i + 1, after)));
    return usual;
}

void judgeGroup(const Trace& trace, std::span<FrameWindow*> group, const FrameBlameOptions& options)
{
    if (group.size() <= options.minNeighbours) return;
    std::vector<int64_t> durations;
    for (const FrameWindow* window : group) durations.push_back(window->t1 - window->t0);
    const int64_t extra = ticksOf(trace, options.extraMs);
    const int64_t side = ticksOf(trace, options.pauseMs);
    for (size_t i = 0; i < group.size(); ++i)
    {
        int64_t median = localMedian(durations, i, side, options);
        bool slow = (double)durations[i] > options.ratio * (double)median && durations[i] > median + extra;
        group[i]->median = median;
        group[i]->verdict = slow ? FrameVerdict::Slow : FrameVerdict::Normal;
    }
}

void judgeSequence(const Trace& trace, FrameSequence& sequence, const FrameBlameOptions& options)
{
    const int64_t pause = ticksOf(trace, options.pauseMs);
    std::vector<AwaySpan> away = awaySpans(trace, sequence.process);
    const auto presented = [&](const FrameWindow& window) { return trace.graphics.frames[window.frame].presentStart; };
    if (!sequence.frames.empty() && awayShare(away, presented(sequence.frames.front()), presented(sequence.frames.back())) > options.mostAway) away.clear();
    std::vector<FrameWindow*> group;
    int64_t previousEnd = 0;
    for (FrameWindow& window : sequence.frames)
    {
        const GameFrame& frame = trace.graphics.frames[window.frame];
        int64_t t0 = frame.cpuStart ? frame.cpuStart : previousEnd;
        int64_t t1 = frame.presentEnd ? frame.presentEnd : frame.presentStart;
        previousEnd = t1;
        // There are no data about what happened outside the capture.
        if (!t0 || t0 < trace.start || t1 > trace.end || t1 <= t0) continue;
        window.t0 = t0;
        window.t1 = t1;
        if (t1 - t0 >= pause)
        {
            // The frames before a pause are not comparable with the ones after it.
            window.verdict = FrameVerdict::Pause;
            judgeGroup(trace, group, options);
            group.clear();
            continue;
        }
        // The ones before and after it are still comparable with each other.
        if (awayShare(away, t0, t1) > 0) window.verdict = FrameVerdict::Away;
        else group.push_back(&window);
    }
    judgeGroup(trace, group, options);
}

// A program that draws on demand can take long between two frames just because it had nothing to draw.
void forgiveIdleGaps(const Trace& trace, FrameSequence& sequence)
{
    const std::vector<uint32_t> threads = threadsOf(trace, sequence.process);
    for (FrameWindow& window : sequence.frames)
    {
        const GameFrame& frame = trace.graphics.frames[window.frame];
        if (window.verdict == FrameVerdict::Slow && wasIdle(trace, sequence.process, threads, frame.thread, window.t0, frame.presentStart)) window.verdict = FrameVerdict::Idle;
    }
}

// ---- Causes of a segment ---------------------------------------------------

struct CauseDetail
{
    uint32_t thread = kNoIndex;
    Frame routine = 0;
    auto operator<=>(const CauseDetail&) const = default;
};

struct Attribution
{
    CauseId id;
    CauseDetail detail;
};

Attribution attribute(const Trace& trace, const ChainSegment& segment)
{
    auto of = [&](CauseCategory category, uint32_t thread)
    {
        return Attribution{ { category, segment.kind, trace.processOf(thread) }, { thread } };
    };
    switch (segment.kind)
    {
    case SegmentKind::Running:
        return of(segment.hop ? CauseCategory::OtherThread : CauseCategory::OwnCpu, segment.thread);
    case SegmentKind::Ready:
        // It gave up the CPU to wait for something, so whoever ran meanwhile is not to blame.
        if (segment.yielded) return of(segment.hop ? CauseCategory::OtherThread : CauseCategory::DeliberateWait, segment.thread);
        if (trace.threads[segment.occupant].tid == 0) return of(CauseCategory::SchedulerDelay, segment.thread);
        return of(CauseCategory::Preempted, segment.occupant);
    case SegmentKind::Interrupt:
    {
        Frame routine = trace.interrupts[segment.interrupt].routine;
        return { { CauseCategory::Interrupt, segment.kind, kNoIndex, frameModule(routine) }, { kNoIndex, routine } };
    }
    case SegmentKind::Disk:
        return of(CauseCategory::Disk, trace.schedule.io[segment.io].thread);
    case SegmentKind::FileCall:
        return of(CauseCategory::Disk, segment.thread);
    case SegmentKind::HardFault:
        return of(CauseCategory::HardFault, segment.thread);
    case SegmentKind::Gpu:
    {
        uint32_t process = segment.packet != kNoIndex ? trace.graphics.packets[segment.packet].process : trace.graphics.frames[segment.frame].process;
        return { { CauseCategory::Gpu, segment.kind, process }, {} };
    }
    case SegmentKind::VideoMemory:
    {
        const MemoryWait& wait = trace.graphics.memoryWaits[segment.memoryWait];
        return { { CauseCategory::Gpu, segment.kind, wait.process }, { wait.thread } };
    }
    case SegmentKind::Timer:
        // For the thread that waits, the sleep of another thread is not deliberate.
        return of(segment.hop ? CauseCategory::OtherThread : CauseCategory::DeliberateWait, segment.thread);
    case SegmentKind::Vsync:
        return of(CauseCategory::DeliberateWait, segment.thread);
    case SegmentKind::Unknown:
        break;
    }
    return {};
}

struct Tally
{
    int64_t total = 0;
    std::map<CauseDetail, int64_t> details;
    CounterTotals counters;             // only while it was running
    int64_t inPipelines = 0;            // part of total inside calls that create pipelines
    std::vector<uint32_t> pipelines;

    void add(const CauseDetail& detail, int64_t ticks) { total += ticks; details[detail] += ticks; }
    // By thread, and only those with time left after taking away the usual.
    std::vector<ThreadShare> byThread() const
    {
        std::map<uint32_t, int64_t> sums;
        for (const auto& [detail, ticks] : details) if (detail.thread != kNoIndex) sums[detail.thread] += ticks;
        std::vector<ThreadShare> threads;
        for (const auto& [thread, ticks] : sums) if (ticks > 0) threads.push_back({ thread, ticks });
        std::ranges::stable_sort(threads, std::ranges::greater{}, &ThreadShare::ticks);
        return threads;
    }
    const CauseDetail& largest() const { return std::ranges::max_element(details, {}, [](const auto& d) { return d.second; })->first; }
};
struct Breakdown : std::map<CauseId, Tally>
{
    int64_t undecided = 0;              // as in WakeChain
};

// Whether it can stop a thread whatever the thread is doing.
bool comesFromOutside(CauseCategory category)
{
    return category == CauseCategory::Interrupt || category == CauseCategory::Preempted || category == CauseCategory::SchedulerDelay || category == CauseCategory::Gpu;
}

Breakdown breakDown(const Trace& trace, const WakeChain& chain, const CounterMeter& meter, const PipelineIndex& pipelines)
{
    Breakdown breakdown;
    breakdown.undecided = chain.undecided;
    for (const ChainSegment& segment : chain.segments)
    {
        Attribution cause = attribute(trace, segment);
        Tally& tally = breakdown[cause.id];
        tally.add(cause.detail, segment.t1 - segment.t0);
        if (!comesFromOutside(cause.id.category)) tally.inPipelines += pipelines.inside(chain, segment, tally.pipelines);
        if (segment.kind == SegmentKind::Running && segment.run < trace.schedule.runs.size())
            tally.counters += meter.onCpu(trace.schedule.runs[segment.run].cpu, segment.t0, segment.t1);
    }
    return breakdown;
}

// ---- Blame for a frame -----------------------------------------------------

class Blamer
{
public:
    Blamer(const Trace& trace, FrameNamer* namer, const FrameBlameOptions& options)
        : trace_(trace), options_(options), walker_(trace, namer, options.chain), meter_(trace), habits_(trace), pipelines_(trace)
    {
        for (const Sample& sample : trace.samples)
        {
            if (sampled_.size() <= sample.cpu) sampled_.resize((size_t)sample.cpu + 1, { INT64_MAX, INT64_MIN });
            auto& [first, last] = sampled_[sample.cpu];
            first = std::min(first, sample.time);
            last = std::max(last, sample.time);
        }
    }

    SlowFrame blame(const FrameSequence& sequence, size_t position)
    {
        SlowFrame slow;
        slow.window = sequence.frames[position];
        slow.chain = walk(slow.window);
        Breakdown own = breakDown(trace_, slow.chain, meter_, pipelines_);
        compare(slow, own, referencesFor(sequence, position, slow.comparedWith));
        settleInduced(slow);
        rank(slow);
        judge(slow);
        return slow;
    }

    // The normal frames that were needed since the last call, sorted.
    std::vector<NormalFrame> takeNormal()
    {
        std::vector<NormalFrame> frames;
        for (auto& [frame, normal] : normal_) frames.push_back(std::move(normal.frame));
        normal_.clear();
        std::ranges::sort(frames, {}, &NormalFrame::frame);
        return frames;
    }

private:
    WakeChain walk(const FrameWindow& window)
    {
        return walker_.walk(trace_.graphics.frames[window.frame].thread, window.t0, window.t1);
    }

    // The nearest normal frames. Those far from the median are left out: they are often short because
    // they make up for a stutter, and do not represent an ordinary frame.
    std::vector<const Breakdown*> referencesFor(const FrameSequence& sequence, size_t position, std::vector<uint32_t>& which)
    {
        const auto& frames = sequence.frames;
        const int64_t median = frames[position].median;
        const size_t reach = 2 * (size_t)options_.medianFrames;
        std::vector<const FrameWindow*> close, others;
        for (size_t distance = 1; distance <= reach && close.size() < options_.referenceFrames; ++distance)
        {
            for (size_t i : { position - distance, position + distance })
            {
                if (i >= frames.size() || frames[i].verdict != FrameVerdict::Normal) continue;
                int64_t duration = frames[i].t1 - frames[i].t0;
                (std::abs(duration - median) <= median / 4 ? close : others).push_back(&frames[i]);
            }
        }
        if (close.empty()) close = std::move(others);
        if (close.size() > options_.referenceFrames) close.resize(options_.referenceFrames);

        std::vector<const Breakdown*> references;
        for (const FrameWindow* window : close)
        {
            // Kept, because consecutive stutters share neighbours.
            auto [it, added] = normal_.try_emplace(window->frame);
            if (added)
            {
                const WakeChain chain = walk(*window);
                it->second = { breakDown(trace_, chain, meter_, pipelines_), { window->frame, window->t0, window->t1, workIn(chain) } };
            }
            references.push_back(&it->second.parts);
            which.push_back(window->frame);
        }
        return references;
    }

    // Uses the mean and not the median, because the means of the parts add up to the mean of the total
    // and the excess matches to the tick. Odd frames were already left out when choosing the references.
    void compare(SlowFrame& slow, Breakdown& own, const std::vector<const Breakdown*>& references)
    {
        slow.references = (uint32_t)references.size();
        const int64_t count = std::max<int64_t>(1, (int64_t)references.size());
        std::map<CauseId, Tally> sums;
        int64_t undecided = own.undecided * count;
        for (const Breakdown* reference : references)
        {
            undecided -= reference->undecided;
            for (const auto& [key, tally] : *reference)
            {
                for (const auto& [detail, ticks] : tally.details) sums[key].add(detail, ticks);
                sums[key].counters += tally.counters;
                sums[key].inPipelines += tally.inPipelines;
            }
        }
        for (const auto& [key, sum] : sums) own.try_emplace(key);

        std::map<CauseId, FrameCause> causes;
        for (auto& [key, tally] : own)
        {
            auto usual = sums.find(key);
            FrameCause cause{ .category = key.category, .what = key.what, .process = key.process };
            cause.total = tally.total;
            cause.typical = usual == sums.end() ? 0 : usual->second.total / count;
            cause.excess = cause.total - cause.typical;
            slow.typical += cause.typical;
            if (cause.excess < 0) slow.saved -= std::exchange(cause.excess, 0);

            const int64_t usualInPipelines = usual == sums.end() ? 0 : usual->second.inPipelines / count;
            cause.extraInPipelines = std::clamp<int64_t>(tally.inPipelines - usualInPipelines, 0, cause.excess);
            cause.creatingPipelines = cause.extraInPipelines > 0 && cause.extraInPipelines * 2 >= cause.excess;
            std::ranges::sort(tally.pipelines);
            const auto repeated = std::ranges::unique(tally.pipelines);
            tally.pipelines.erase(repeated.begin(), repeated.end());
            cause.pipelines = std::move(tally.pipelines);

            // The one to blame is the one that grew most, not the one with most time.
            if (usual != sums.end())
                for (const auto& [detail, ticks] : usual->second.details) tally.details[detail] -= ticks / count;
            cause.thread = tally.largest().thread;
            cause.routine = tally.largest().routine;
            if (cause.excess > 0) cause.threads = tally.byThread();
            if (key.what == SegmentKind::Running && cause.excess > 0)
            {
                cause.work = compareWork(trace_, usual == sums.end() ? CounterTotals() : usual->second.counters.scaled(1.0 / (double)count), tally.counters);
                cause.work.core = habits_.compare(cause.thread, whereItRan(slow.chain, cause.thread));
            }
            causes.emplace(key, std::move(cause));
        }
        slow.excess = slow.window.t1 - slow.window.t0 - slow.typical;
        // Only what exceeds the usual counts, and only if it is large enough to be told.
        slow.undecided = undecided > 0 && undecided / count * kWorthTelling >= slow.excess;

        for (uint32_t i = 0; i < slow.chain.segments.size(); ++i)
            causes[attribute(trace_, slow.chain.segments[i]).id].segments.push_back(i);
        auto length = [&](uint32_t i) { return slow.chain.segments[i].t1 - slow.chain.segments[i].t0; };
        for (auto& [key, cause] : causes)
        {
            std::ranges::stable_sort(cause.segments, std::ranges::greater{}, length);
            if (key.category == CauseCategory::Unknown) slow.unexplained = std::move(cause);
            else if (cause.excess > 0) slow.causes.push_back(std::move(cause));
        }
    }

    CpuTimes whereItRan(const WakeChain& chain, uint32_t thread) const
    {
        CpuTimes times(trace_.cpus);
        for (const ChainSegment& s : chain.segments)
            if (s.kind == SegmentKind::Running && s.run < trace_.schedule.runs.size())
                if (const Run& run = trace_.schedule.runs[s.run]; run.thread == thread && run.cpu < times.size()) times[run.cpu] += s.t1 - s.t0;
        return times;
    }

    // The wait for the display grows in steps of a whole refresh. If the rest of the frame grew by more
    // than the time that a normal frame has to spare before the refresh, the longer wait is a consequence
    // and not a cause.
    void settleInduced(SlowFrame& slow)
    {
        auto vsync = std::ranges::find(slow.causes, SegmentKind::Vsync, &FrameCause::what);
        if (vsync == slow.causes.end()) return settleLimiter(slow);
        int64_t growth = slow.excess - vsync->excess;
        vsync->induced = growth >= std::max(vsync->typical, ticksOf(trace_, kMinGrowthMs));
    }

    // The same happens with a frame limiter that works in fixed turns: a frame that misses its turn sleeps
    // until the next one. It is recognized because the frame lasts a whole number of turns.
    void settleLimiter(SlowFrame& slow)
    {
        auto sleep = std::ranges::find_if(slow.causes, [](const FrameCause& c) { return c.category == CauseCategory::DeliberateWait && c.what == SegmentKind::Timer; });
        const int64_t turn = slow.typical, duration = slow.window.t1 - slow.window.t0;
        if (sleep == slow.causes.end() || turn <= 0 || sleep->typical <= 0 || sleep->excess > turn) return;
        const int64_t off = std::abs(duration - (duration + turn / 2) / turn * turn);
        const int64_t growth = slow.excess - sleep->excess;
        sleep->induced = off <= turn / 20 && growth >= std::max(sleep->typical, ticksOf(trace_, kMinGrowthMs));
    }

    void rank(SlowFrame& slow)
    {
        std::ranges::stable_sort(slow.causes, [](const FrameCause& a, const FrameCause& b)
        {
            return std::tie(a.induced, b.excess) < std::tie(b.induced, a.excess);
        });
        if (!slow.causes.empty() && !slow.causes[0].induced && slow.causes[0].excess >= slow.unexplained.excess)
            slow.category = slow.causes[0].category;
    }

    void judge(SlowFrame& slow)
    {
        int64_t toExplain = slow.excess;
        for (const FrameCause& cause : slow.causes) if (cause.induced) toExplain -= cause.excess;
        if (!trace_.nearlyComplete()) slow.doubts |= kLostEvents;
        if ((double)slow.unexplained.excess > options_.maxUnexplained * (double)std::max<int64_t>(0, toExplain)) slow.doubts |= kUnexplained;
        if (slow.references < kMinReferences) slow.doubts |= kFewReferences;
        if (stoppedCpu(slow)) slow.doubts |= kFewSamples;
        // With events missing or a CPU that was stopped, the figures of the work are not reliable.
        if (slow.doubts & (kLostEvents | kFewReferences | kFewSamples))
            for (FrameCause& cause : slow.causes) cause.work.cause = WorkCause::Unknown, cause.work.core = {};
    }

    // Firmware and hypervisors can stop a CPU without Windows noticing. The thread seems to have been
    // running, and only the missing samples reveal it.
    bool stoppedCpu(const SlowFrame& slow) const
    {
        const double interval = trace_.interval100ns * (double)trace_.frequency / 1e7;
        if (interval <= 0) return false;
        struct Seen { int64_t ticks = 0; uint32_t samples = 0; };
        std::map<uint32_t, Seen> runs;
        for (const ChainSegment& s : slow.chain.segments)
        {
            // Interrupts have their own segments, so this time does not include them.
            if (s.kind != SegmentKind::Running || s.run >= trace_.schedule.runs.size()) continue;
            const uint32_t cpu = trace_.schedule.runs[s.run].cpu;
            // Before its first sample and after its last one, a CPU may not have been sampled at all.
            if (cpu >= sampled_.size() || s.t0 < sampled_[cpu].first || s.t1 > sampled_[cpu].second) continue;
            Seen& seen = runs[s.run];
            seen.ticks += s.t1 - s.t0;
            auto sample = std::ranges::lower_bound(trace_.samples, s.t0, {}, &Sample::time);
            for (; sample != trace_.samples.end() && sample->time < s.t1; ++sample) seen.samples += sample->cpu == cpu;
        }
        return std::ranges::any_of(runs, [&](const auto& entry)
        {
            const double ticks = (double)entry.second.ticks, sampled = entry.second.samples * interval;
            return ticks >= kSampledIntervals * interval && sampled < kMinSampled * ticks
                && ticks - sampled > options_.maxUnexplained * (double)slow.excess;
        });
    }

    const Trace& trace_;
    const FrameBlameOptions& options_;
    WakeChainWalker walker_;
    CounterMeter meter_;
    CoreHabits habits_;
    PipelineIndex pipelines_;
    struct Normal
    {
        Breakdown parts;
        NormalFrame frame;
    };
    std::unordered_map<uint32_t, Normal> normal_;
    std::vector<std::pair<int64_t, int64_t>> sampled_;      // first and last sample of each CPU
};

// ---- What the screen says --------------------------------------------------

// Whether the screen kept its pace when the frame was late, by the same rule that made the frame slow.
// Empty if it cannot be known. shown: the times when the screen changed, in order.
std::optional<bool> keptPace(const Trace& trace, const FrameWindow& window, std::span<const int64_t> shown, const FrameBlameOptions& options)
{
    const int64_t own = trace.graphics.frames[window.frame].shown;
    const size_t next = (size_t)(std::ranges::lower_bound(shown, own ? own : window.t1) - shown.begin());
    if (!next || next >= shown.size()) return {};
    std::vector<int64_t> around;
    const size_t side = options.medianFrames / 2;
    for (size_t i = next > side ? next - side : 1; i < shown.size() && i <= next + side; ++i) if (i != next) around.push_back(shown[i] - shown[i - 1]);
    if (around.size() < options.minNeighbours) return {};
    const int64_t gap = shown[next] - shown[next - 1], usual = medianOf(around);
    return (double)gap <= options.ratio * (double)usual || gap <= usual + ticksOf(trace, options.extraMs);
}

DisplayCheck checkDisplay(const Trace& trace, const FrameSequence& sequence, std::vector<SlowFrame>& slow, const FrameBlameOptions& options)
{
    // Any game has a few of these, because a refresh or a queue hides some delays: in a game at 94 fps on a
    // 60 Hz screen, one frame in 50 was slow without the screen noticing. Where the times of Present mean
    // nothing, it is one in four or more.
    constexpr uint32_t kMany = 10, kMinHidden = 8;      // one frame in kMany, and at least kMinHidden
    DisplayCheck check;
    std::vector<int64_t> shown;
    for (const FrameWindow& window : sequence.frames)
    {
        const GameFrame& frame = trace.graphics.frames[window.frame];
        if (frame.shown) shown.push_back(frame.shown);
        if (window.verdict != FrameVerdict::Normal && window.verdict != FrameVerdict::Slow) continue;
        ++check.frames;
        check.known += frame.shown || frame.dropped;
        check.neverShown += frame.dropped;
    }
    if (check.known * 2 < check.frames) return check;
    std::ranges::sort(shown);

    std::vector<SlowFrame*> hidden;
    uint32_t compared = 0;
    for (SlowFrame& frame : slow)
    {
        std::optional<bool> kept = keptPace(trace, frame.window, shown, options);
        compared += kept.has_value();
        if (kept.value_or(false)) hidden.push_back(&frame);
    }
    check.notSeen = (uint32_t)hidden.size();
    check.rhythmDiffers = check.notSeen >= kMinHidden && check.notSeen * 2 >= compared && check.notSeen * kMany >= check.frames;
    if (check.rhythmDiffers) for (SlowFrame* frame : hidden) frame->doubts |= kNotSeen;
    return check;
}

// ---- Summary ---------------------------------------------------------------

// When the slow frame happened, to look for a rhythm. The moment of the cause is better than the end of the
// frame, which also depends on which part of the frame it hit.
int64_t hitchTime(const SlowFrame& slow)
{
    if (slow.category == CauseCategory::Unknown || slow.causes[0].segments.empty()) return slow.window.t1;
    return slow.chain.segments[slow.causes[0].segments[0]].t0;
}

Periodicity periodOf(std::vector<const SlowFrame*> slow)
{
    if (slow.empty()) return {};
    std::vector<int64_t> times, medians;
    const FrameWindow* previous = nullptr;
    for (const SlowFrame* frame : slow)
    {
        // Consecutive slow frames count as one. Otherwise, the rhythm found would be that of the frames.
        const bool follows = previous && frame->window.t0 <= previous->t1;
        previous = &frame->window;
        if (follows) continue;
        times.push_back(hitchTime(*frame));
        medians.push_back(frame->window.median);
    }
    std::ranges::sort(times);
    return findPeriod(times, medianOf(medians) / 2);
}

std::vector<CauseTotal> totalCauses(std::span<const SlowFrame* const> frames, bool withPeriod)
{
    struct Sum
    {
        CauseTotal total;
        Tally tally;
        std::vector<const SlowFrame*> led;
    };
    std::map<CauseId, Sum> sums;
    for (const SlowFrame* slow : frames)
    {
        for (const FrameCause& cause : slow->causes)
        {
            if (cause.induced) continue;
            Sum& sum = sums[idOf(cause)];
            const int64_t lost = lostTo(*slow, cause);
            sum.total.excess += lost;
            // What its threads took can be more than the cause, because others may have taken less than usual.
            double all = 0;
            for (const ThreadShare& share : cause.threads) all += (double)share.ticks;
            for (const ThreadShare& share : cause.threads) sum.tally.details[{ share.thread, cause.routine }] += (int64_t)((double)lost * (double)share.ticks / all);
            if (cause.threads.empty()) sum.tally.details[{ cause.thread, cause.routine }] += lost;
            ++sum.total.frames;
            if (sum.total.worstFrame == kNoIndex || lost > sum.total.worst)
            {
                sum.total.worst = lost;
                sum.total.worstFrame = slow->window.frame;
            }
            if (&cause == &slow->causes[0] && slow->category != CauseCategory::Unknown) sum.led.push_back(slow);
        }
    }

    std::vector<CauseTotal> totals;
    for (auto& [id, sum] : sums)
    {
        CauseTotal& total = sum.total;
        total.creatingPipelines = id.creatingPipelines;
        total.category = id.category;
        total.what = id.what;
        total.process = id.process;
        total.thread = sum.tally.largest().thread;
        total.routine = sum.tally.largest().routine;
        total.threads = sum.tally.byThread();
        total.leading = (uint32_t)sum.led.size();
        if (withPeriod) total.period = periodOf(std::move(sum.led));
        totals.push_back(total);
    }
    std::ranges::stable_sort(totals, std::ranges::greater{}, &CauseTotal::excess);
    return totals;
}

std::vector<const SlowFrame*> pointersTo(const std::vector<SlowFrame>& slow)
{
    std::vector<const SlowFrame*> pointers;
    for (const SlowFrame& frame : slow) pointers.push_back(&frame);
    return pointers;
}

}

int64_t lostTo(const SlowFrame& slow, const FrameCause& part)
{
    if (part.induced || part.excess <= 0 || slow.excess <= 0) return 0;
    int64_t all = slow.unexplained.excess;
    for (const FrameCause& cause : slow.causes) if (!cause.induced) all += cause.excess;
    return all == slow.excess ? part.excess : (int64_t)((double)part.excess * (double)slow.excess / (double)all);
}

std::vector<WorkSpan> workIn(const WakeChain& chain)
{
    std::vector<WorkSpan> work;
    for (const ChainSegment& s : chain.segments)
        if (s.kind == SegmentKind::Running) work.push_back({ s.t0, s.t1, s.thread, s.hop ? CauseCategory::OtherThread : CauseCategory::OwnCpu });
    return work;
}

bool isMostlyUnexplained(const SlowFrame& slow) { return lostTo(slow, slow.unexplained) * 2 >= slow.excess; }

int64_t timeLost(const SequenceBlame& blame)
{
    int64_t lost = 0;
    for (const SlowFrame& slow : blame.slow) lost += std::max<int64_t>(slow.excess, 0);
    return lost;
}

std::vector<FrameSequence> judgeFrames(const Trace& trace, const FrameBlameOptions& options)
{
    std::map<std::pair<uint32_t, uint64_t>, FrameSequence> byChain;
    for (uint32_t i = 0; i < trace.graphics.frames.size(); ++i)
    {
        const GameFrame& frame = trace.graphics.frames[i];
        if ((options.process != kNoIndex && frame.process != options.process) || isGenerated(frame.origin)) continue;
        FrameSequence& sequence = byChain[{ frame.process, frame.swapChain }];
        sequence.process = frame.process;
        sequence.swapChain = frame.swapChain;
        sequence.frames.push_back({ .frame = i });
    }

    const std::vector<ProgramFrames> programs = options.programs ? options.programs->programs : choosePrograms(trace).programs;
    std::vector<FrameSequence> sequences;
    for (auto& [key, sequence] : byChain)
    {
        judgeSequence(trace, sequence, options);
        sequence.onDemand = std::ranges::any_of(programs, [&](const ProgramFrames& p) { return p.onDemand && p.process == sequence.process; });
        if (sequence.onDemand) forgiveIdleGaps(trace, sequence);
        sequences.push_back(std::move(sequence));
    }
    return sequences;
}

CauseId idOf(const FrameCause& cause)
{
    return { cause.category, cause.what, cause.process, cause.category == CauseCategory::Interrupt ? frameModule(cause.routine) : 0, cause.creatingPipelines };
}

CauseId idOf(const CauseTotal& total)
{
    return { total.category, total.what, total.process, total.category == CauseCategory::Interrupt ? frameModule(total.routine) : 0, total.creatingPipelines };
}

FrameBlame blameFrames(const Trace& trace, FrameNamer* namer, const FrameBlameOptions& options)
{
    return blameJudged(trace, judgeFrames(trace, options), namer, options);
}

FrameBlame blameJudged(const Trace& trace, std::vector<FrameSequence> sequences, FrameNamer* namer, const FrameBlameOptions& options)
{
    FrameBlame result;
    Blamer blamer(trace, namer, options);
    for (FrameSequence& sequence : sequences)
    {
        SequenceBlame blame;
        for (size_t i = 0; i < sequence.frames.size(); ++i)
        {
            if (sequence.frames[i].verdict != FrameVerdict::Slow) continue;
            blame.slow.push_back(blamer.blame(sequence, i));
            blame.unexplained += lostTo(blame.slow.back(), blame.slow.back().unexplained);
            if (!blame.slow.back().undecided) continue;
            ++blame.undecided;
            blame.kernelNames = std::min(blame.kernelNames, blame.slow.back().chain.kernelNames);
        }
        blame.normal = blamer.takeNormal();
        blame.display = checkDisplay(trace, sequence, blame.slow, options);
        blame.conclusive = (uint32_t)std::ranges::count_if(blame.slow, &SlowFrame::conclusive);
        auto slow = pointersTo(blame.slow);
        blame.causes = totalCauses(slow, true);
        blame.period = periodOf(slow);
        blame.sequence = std::move(sequence);
        result.sequences.push_back(std::move(blame));
    }

    std::vector<const SlowFrame*> all;
    for (const SequenceBlame& blame : result.sequences) all.append_range(pointersTo(blame.slow));
    result.causes = totalCauses(all, false);
    return result;
}

SegmentCause causeOf(const Trace& trace, const ChainSegment& segment)
{
    const Attribution found = attribute(trace, segment);
    return { .category = found.id.category, .process = found.id.process, .thread = found.detail.thread, .routine = found.detail.routine };
}

std::vector<uint32_t> causeSamples(const Trace& trace, const SlowFrame& slow, const FrameCause& cause)
{
    std::vector<const ChainSegment*> segments;
    for (uint32_t i : cause.segments) segments.push_back(&slow.chain.segments[i]);
    std::ranges::sort(segments, {}, &ChainSegment::t0);

    auto belongs = [&](const Sample& sample, const ChainSegment& segment)
    {
        switch (segment.kind)
        {
        case SegmentKind::Running: return !sample.inInterrupt && sample.thread == segment.thread;
        case SegmentKind::Ready: return !segment.yielded && !sample.inInterrupt && sample.thread == segment.occupant;
        case SegmentKind::Interrupt: return sample.inInterrupt && sample.cpu == trace.interrupts[segment.interrupt].cpu;
        default: return false;
        }
    };
    std::vector<uint32_t> samples;
    if (segments.empty()) return samples;
    const auto first = std::ranges::lower_bound(trace.samples, segments.front()->t0, {}, &Sample::time);
    for (uint32_t i = (uint32_t)(first - trace.samples.begin()); i < trace.samples.size(); ++i)
    {
        const Sample& sample = trace.samples[i];
        if (sample.time >= segments.back()->t1) break;
        auto next = std::ranges::upper_bound(segments, sample.time, {}, &ChainSegment::t0);
        if (next == segments.begin()) continue;
        const ChainSegment& segment = **std::prev(next);
        if (sample.time < segment.t1 && belongs(sample, segment)) samples.push_back(i);
    }
    return samples;
}
}

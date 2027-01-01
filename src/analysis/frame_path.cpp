#include "analysis/frame_path.h"

#include <algorithm>
#include <charconv>
#include <map>
#include <tuple>

namespace kprof
{
namespace
{
struct LossSum
{
    PathLoss loss;
    std::map<std::pair<uint32_t, Frame>, int64_t> details;      // thread, routine
};
using LossKey = std::tuple<CauseCategory, uint32_t, uint32_t>;

// What the game does by itself is not a loss: its work, its own pauses and what it asks of the graphics card.
bool isWork(const SegmentCause& cause, const ChainSegment& segment, uint32_t game)
{
    switch (cause.category)
    {
    case CauseCategory::OwnCpu:
    case CauseCategory::DeliberateWait:
    case CauseCategory::Unknown:     return true;
    case CauseCategory::Gpu:         return cause.process == game;
    case CauseCategory::OtherThread: return cause.process == game || segment.kind != SegmentKind::Running;
    default:                         return false;
    }
}

template <class Key> std::pair<Key, int64_t> largestOf(const std::map<Key, int64_t>& sums)
{
    const auto most = std::ranges::max_element(sums, {}, [](const auto& entry) { return entry.second; });
    return most == sums.end() ? std::pair<Key, int64_t>{} : std::pair<Key, int64_t>{ *most };
}

// How long the logical CPU was running something. It also adds the time to each process.
int64_t busyTime(const Trace& trace, uint32_t cpu, int64_t t0, int64_t t1, std::map<uint32_t, int64_t>& byProcess)
{
    const auto runs = trace.schedule.ofCpu(cpu);
    int64_t busy = 0;
    for (auto run = std::ranges::upper_bound(runs, t0, {}, &Run::t1); run != runs.end() && run->t0 < t1; ++run)
    {
        if (run->thread >= trace.threads.size() || !trace.threads[run->thread].tid) continue;
        const int64_t length = std::min(t1, run->t1) - std::max(t0, run->t0);
        busy += length;
        byProcess[trace.threads[run->thread].process] += length;
    }
    return busy;
}

// Compares the instructions per second of the runs that shared their core nearly all the time and of those that hardly did.
class SharedSpeed
{
public:
    explicit SharedSpeed(const Trace& trace) : trace_(trace), meter_(trace) {}
    void add(const Run& run, int64_t busy)
    {
        constexpr double kNearly = 0.9;
        const double share = (double)busy / (double)(run.t1 - run.t0);
        if (share >= kNearly) shared_ += meter_.onCpu(run.cpu, run.t0, run.t1);
        else if (share <= 1 - kNearly) alone_ += meter_.onCpu(run.cpu, run.t0, run.t1);
    }
    std::optional<double> ratio() const
    {
        constexpr double kEnoughMs = 50;
        const int instructions = rolesOf(trace_.counters.names).instructions;
        const double enough = kEnoughMs * (double)trace_.frequency / 1000;
        if (instructions < 0 || shared_.counted < enough || alone_.counted < enough) return {};
        const double alone = alone_.counts[(size_t)instructions] / alone_.counted;
        return alone > 0 ? std::optional(shared_.counts[(size_t)instructions] / shared_.counted / alone) : std::nullopt;
    }

private:
    const Trace& trace_;
    CounterMeter meter_;
    CounterTotals shared_, alone_;
};
}

FramePath followFrames(const Trace& trace, const FrameSeries& series, FrameNamer* namer, std::stop_token stop)
{
    FramePath path;
    if (!series.limitsKnown) return path;
    std::map<LossKey, LossSum> sums;
    std::map<uint32_t, int64_t> work;
    WakeChainWalker walker(trace, namer);
    for (const FrameFacts& frame : series.frames)
    {
        if (!frame.counts()) continue;
        if (stop.stop_requested()) return {};
        ++path.frames;
        path.time += frame.time();
        std::map<LossSum*, int64_t> here;
        for (const ChainSegment& segment : walker.walk(trace.graphics.frames[frame.window.frame].thread, frame.window.t0, frame.window.t1).segments)
        {
            const SegmentCause cause = causeOf(trace, segment);
            const int64_t length = segment.t1 - segment.t0;
            if (segment.kind == SegmentKind::Running && cause.process == series.process) work[segment.thread] += length;
            if (isWork(cause, segment, series.process)) continue;
            const uint32_t module = cause.category == CauseCategory::Interrupt ? frameModule(cause.routine) : 0;
            LossSum& sum = sums[{ cause.category, cause.process, module }];
            sum.loss.category = cause.category;
            sum.loss.process = cause.process;
            sum.loss.module = module;
            sum.details[{ cause.thread, cause.routine }] += length;
            here[&sum] += length;
        }
        for (const auto& [sum, ticks] : here)
        {
            sum->loss.total += ticks;
            ++sum->loss.frames;
            if (ticks > sum->loss.worst) sum->loss.worst = ticks, sum->loss.worstFrame = frame.window.frame;
        }
    }
    for (auto& [key, sum] : sums)
    {
        std::tie(sum.loss.thread, sum.loss.routine) = largestOf(sum.details).first;
        path.losses.push_back(sum.loss);
    }
    std::ranges::stable_sort(path.losses, std::greater{}, &PathLoss::total);
    if (!work.empty()) std::tie(path.mainThread, path.mainWork) = largestOf(work);
    return path;
}

std::vector<std::vector<uint32_t>> coreSiblings(const Trace& trace)
{
    const std::string* cores = trace.setting("shared_cores");       // "0+1 2+3", or "none"
    if (!cores) return {};
    std::vector<std::vector<uint32_t>> siblings(trace.cpus);
    if (*cores == "none") return siblings;
    const char *at = cores->data(), *const end = at + cores->size();
    std::vector<uint32_t> core;
    while (at < end)
    {
        uint32_t cpu = 0;
        const auto [next, error] = std::from_chars(at, end, cpu);
        if (error != std::errc{} || cpu >= trace.cpus) return {};
        core.push_back(cpu);
        at = next;
        if (at < end && *at != '+' && *at != ' ') return {};
        if (at < end && *at++ == '+') continue;
        for (uint32_t one : core)
            for (uint32_t other : core)
                if (one != other) siblings[one].push_back(other);
        core.clear();
    }
    return core.empty() ? siblings : std::vector<std::vector<uint32_t>>{};
}

ThreadPlacement placementOf(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1)
{
    ThreadPlacement placement;
    const std::vector<std::vector<uint32_t>> siblings = coreSiblings(trace);
    placement.coresKnown = !siblings.empty();
    std::map<uint32_t, int64_t> byCpu, neighbours;
    SharedSpeed speed(trace);
    const Run* previous = nullptr;
    for (uint32_t index : trace.schedule.ofThread(thread))
    {
        const Run& run = trace.schedule.runs[index];
        if (run.t0 < t0 || run.t1 > t1 || run.t1 <= run.t0) continue;
        placement.running += run.t1 - run.t0;
        byCpu[run.cpu] += run.t1 - run.t0;
        placement.moves += previous && previous->cpu != run.cpu;
        previous = &run;
        if (run.cpu >= siblings.size() || siblings[run.cpu].empty()) continue;
        int64_t busy = 0;
        for (uint32_t other : siblings[run.cpu]) busy += busyTime(trace, other, run.t0, run.t1, neighbours);
        busy = std::min(busy, run.t1 - run.t0);
        placement.shared += busy;
        if (trace.counters.recorded()) speed.add(run, busy);
    }
    if (!byCpu.empty()) std::tie(placement.cpu, placement.onCpu) = largestOf(byCpu);
    if (!neighbours.empty()) std::tie(placement.sharedWith, placement.sharedWithTicks) = largestOf(neighbours);
    placement.sharedSpeed = speed.ratio();
    return placement;
}
}

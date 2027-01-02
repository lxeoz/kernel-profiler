#include "analysis/frame_stats.h"
#include "analysis/cpu_usage.h"
#include "analysis/input_latency.h"
#include "analysis/pc_use.h"
#include "analysis/screen_motion.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <numeric>

namespace kprof
{
namespace
{
constexpr int kSlowerThan[] = { 60, 30, 20, 10 };
constexpr double kToleranceMs = 0.5;        // at exactly 60 FPS, half of the frames take a little more than 1/60 s

// Shares of the time of a frame.
constexpr double kNoSlack = 0.95;           // with this much work, the graphics card sets the pace
constexpr double kOnPurpose = 0.10;         // with this much waiting on purpose, neither the CPU nor the graphics card does
constexpr double kHeld = 0.20;              // Present only takes this long if something holds the game there
constexpr double kMostly = 0.5;

constexpr double kDominant = 0.6;           // of all the time, to name a single limit
constexpr double kEven = 0.02, kNearlyEven = 0.05;      // how far a frame is from the median
constexpr double kEvenShare = 0.7;          // of the frames that have to be that even
constexpr double kMakesUp = -0.2;           // correlation between a frame and the next one
constexpr size_t kEnoughPairs = 100;        // of frames, for that correlation not to be chance

// What the presenting thread was waiting for, directly or through the threads that woke it, is what limited the frame.
// present: the Present call. When the graphics card falls behind, the driver holds the game inside it, either asleep or
// in a loop, which looks like a limiter or like work.
// cardBusy: drawing for any program. The time that the desktop takes is not time to spare.
FrameLimit limitOf(const WakeChain& chain, const FrameFacts& frame, TickRange present, int64_t cardBusy)
{
    double work = 0, gpu = 0, limiter = 0, screen = 0, held = 0;
    for (const ChainSegment& segment : chain.segments)
    {
        const double length = (double)(segment.t1 - segment.t0);
        if (segment.kind == SegmentKind::Running || segment.kind == SegmentKind::Timer)
            held += (double)std::max<int64_t>(std::min(segment.t1, present.t1) - std::max(segment.t0, present.t0), 0);
        switch (segment.kind)
        {
        case SegmentKind::Running: case SegmentKind::Interrupt: case SegmentKind::Ready: work += length; break;
        case SegmentKind::Gpu: gpu += length; break;
        case SegmentKind::Timer: limiter += length; break;
        case SegmentKind::Vsync: screen += length; break;
        case SegmentKind::Disk: case SegmentKind::HardFault: case SegmentKind::FileCall: case SegmentKind::VideoMemory: case SegmentKind::Unknown: break;
        }
    }
    const double whole = (double)frame.time();
    const bool noSlack = (double)frame.gpuBusy >= kNoSlack * whole;
    if (noSlack && (!frame.gpuAtMost || gpu >= kOnPurpose * whole)) return FrameLimit::Gpu;
    if (held >= kHeld * whole && (double)std::max(cardBusy, frame.gpuBusy) >= kNoSlack * whole) return FrameLimit::Gpu;
    if (limiter + screen >= kOnPurpose * whole) return screen > limiter ? FrameLimit::Vsync : FrameLimit::Limiter;
    if (work + gpu < kMostly * whole) return FrameLimit::Unclear;
    return gpu > work ? FrameLimit::Gpu : FrameLimit::Cpu;
}

double percentileOf(const std::vector<double>& sorted, double p)
{
    const size_t rank = std::clamp<size_t>((size_t)std::ceil(p * (double)sorted.size()), 1, sorted.size());
    return sorted[rank - 1];
}

// A limiter keeps to a timetable: a frame that ends late is followed by a shorter one. Work does not make up for the
// delay of the previous frame.
bool keepsTimetable(const std::vector<const FrameFacts*>& frames, double medianTicks)
{
    const double limit = kNearlyEven * medianTicks;     // a stutter must not decide by itself
    auto late = [&](const FrameFacts* f) { return std::clamp((double)f->time() - medianTicks, -limit, limit); };
    double together = 0, alone = 0;
    size_t pairs = 0;
    for (size_t i = 0; i + 1 < frames.size(); ++i)
    {
        if (frames[i + 1] != frames[i] + 1) continue;   // not consecutive: there is a pause between them
        const double a = late(frames[i]), b = late(frames[i + 1]);
        together += a * b;
        alone += (a * a + b * b) / 2;
        ++pairs;
    }
    return pairs >= kEnoughPairs && together <= kMakesUp * alone && alone > 0;
}

LimitVerdict judgeLimit(const std::vector<const FrameFacts*>& frames, double medianTicks)
{
    LimitVerdict verdict;
    double total = 0;
    for (const FrameFacts* frame : frames)
    {
        verdict.shares[(size_t)frame->limit] += (double)frame->time();
        total += (double)frame->time();
    }
    if (total <= 0) return verdict;
    for (double& share : verdict.shares) share /= total;
    const size_t most = (size_t)(std::ranges::max_element(verdict.shares) - verdict.shares.begin());
    if (verdict.shares[most] >= kDominant) verdict.limit = (FrameLimit)most;
    if (verdict.limit != FrameLimit::Cpu) return verdict;
    auto even = [&](double margin) {
        const auto within = std::ranges::count_if(frames, [&](const FrameFacts* f) { return std::abs((double)f->time() - medianTicks) <= margin * medianTicks; });
        return (double)within >= kEvenShare * (double)frames.size();
    };
    // With other programs around, not even a limiter is exact.
    verdict.steadyCpu = even(kEven) || (even(kNearlyEven) && keepsTimetable(frames, medianTicks));
    if (verdict.steadyCpu) verdict.limit = FrameLimit::Unclear;
    return verdict;
}

void addMode(std::vector<ModeStretch>& modes, const FrameFacts& frame, PresentMode mode)
{
    if (modes.empty() || modes.back().mode != mode) modes.push_back({ .t0 = frame.window.t0, .mode = mode });
    modes.back().t1 = frame.window.t1;
    ++modes.back().frames;
}
}

FrameSeries measureFrameSeries(const Trace& trace, const FrameSequence& sequence, FrameNamer* namer, std::stop_token stop)
{
    FrameSeries series{ .process = sequence.process, .swapChain = sequence.swapChain, .onDemand = sequence.onDemand, .limitsKnown = !trace.schedule.runs.empty() };
    const GpuActivity gpu(trace, sequence.process), card(trace, kNoIndex);
    const GameSteps steps(trace, sequence.process);
    const InputLatency input(trace, sequence.process);
    WakeChainWalker walker(trace, namer);
    for (const FrameWindow& window : sequence.frames)
    {
        if (stop.stop_requested()) break;
        if (window.t1 <= window.t0) continue;
        const GameFrame& frame = trace.graphics.frames[window.frame];
        FrameFacts facts{ .window = window };
        if (gpu.known()) facts.gpuBusy = gpu.within(window.t0, window.t1), facts.gpuTasks = gpu.tasksWithin(window.t0, window.t1);
        facts.gpuAtMost = gpu.estimated();
        if (series.limitsKnown) facts.cpuBusy = runningTime(trace, frame.thread, window.t0, window.t1);
        if (frame.shown > window.t0) facts.latency = frame.shown - window.t0;
        if (steps.known()) facts.parts = steps.of(frame);
        if (input.known()) facts.input = input.of(frame, window.t0);
        if (series.limitsKnown && !isLeftOut(window.verdict)) facts.limit = limitOf(walker.walk(frame.thread, window.t0, window.t1), facts, { frame.presentStart, frame.presentEnd }, card.tasksWithin(window.t0, window.t1)[(size_t)GpuTask::Main]);
        series.frames.push_back(facts);
    }
    measureMotion(trace, steps, series);
    return series;
}

Spread spreadOf(std::vector<double> values)
{
    if (values.empty()) return {};
    std::ranges::sort(values);
    return { .count = values.size(), .average = std::accumulate(values.begin(), values.end(), 0.0) / (double)values.size(), .median = percentileOf(values, 0.5),
        .p95 = percentileOf(values, 0.95), .p99 = percentileOf(values, 0.99), .worst = values.back() };
}

double niceStep(double range, double count)
{
    const double raw = range / std::max(count, 1.0), power = std::pow(10, std::floor(std::log10(raw)));
    for (double factor : { 1.0, 2.0, 5.0 }) if (factor * power >= raw) return factor * power;
    return 10 * power;
}

Distribution distributionOf(const std::vector<double>& times, const Spread& spread)
{
    if (times.empty()) return {};
    constexpr double kBars = 40, kNarrowest = 0.05;     // ms; narrower bars would only show the noise of the clock
    const double low = std::ranges::min(times), high = std::min(spread.worst, std::max(1.25 * spread.p99, 1.5 * spread.median));
    Distribution d{ .step = std::max(niceStep(std::max(high - low, kNarrowest), kBars), kNarrowest) };
    d.from = std::floor(low / d.step) * d.step;
    d.counts.resize((size_t)((high - d.from) / d.step) + 1);
    for (double time : times)
    {
        const size_t bar = (size_t)std::max(0.0, (time - d.from) / d.step);
        if (bar < d.counts.size()) ++d.counts[bar];
        else ++d.beyond;
    }
    return d;
}

GpuTaskTimes usualGpuTasks(const FrameSeries& series)
{
    GpuTaskTimes usual;
    for (size_t i = 0; i < usual.size(); ++i)
    {
        std::vector<int64_t> times;
        for (const FrameFacts& frame : series.frames) if (frame.window.verdict == FrameVerdict::Normal && frame.gpuTasks[i] >= 0) times.push_back(frame.gpuTasks[i]);
        const auto middle = times.begin() + (ptrdiff_t)(times.size() / 2);
        std::ranges::nth_element(times, middle);
        usual[i] = times.empty() ? -1 : *middle;
    }
    return usual;
}

std::vector<GpuTask> tasksToTell(const FrameStats& stats)
{
    constexpr double kLeastMs = 0.01;
    std::vector<GpuTask> tasks;
    for (size_t i = 0; i < stats.gpuTasks.size(); ++i) if (stats.gpuTasks[i].average >= kLeastMs) tasks.push_back((GpuTask)i);
    if (tasks.size() == 1 && tasks[0] == GpuTask::Main) tasks.clear();
    return tasks;
}

std::optional<double> lowFps(std::vector<double> times, double share)
{
    if (times.empty() || (double)times.size() * share < 1 - 1e-9) return {};
    const size_t count = std::min(times.size(), (size_t)std::ceil((double)times.size() * share - 1e-9));
    std::ranges::nth_element(times, times.begin() + (ptrdiff_t)count - 1, std::greater{});
    const double total = std::accumulate(times.begin(), times.begin() + (ptrdiff_t)count, 0.0);
    return total > 0 ? std::optional(1000 * (double)count / total) : std::nullopt;
}

std::optional<double> refreshRate(const Trace& trace)
{
    const std::string* display = trace.setting("display");      // "1920x1080@144"
    if (!display) return {};
    const std::string& text = *display;
    const size_t at = text.find('@');
    if (at == text.npos) return {};
    double hz = 0;
    auto [end, error] = std::from_chars(text.data() + at + 1, text.data() + text.size(), hz);
    return error == std::errc{} && hz >= 10 && hz <= 2000 ? std::optional(hz) : std::nullopt;
}

namespace
{
void addScreen(const Trace& trace, uint32_t process, FrameStats& stats)
{
    const std::vector<Screen>& screens = trace.pc.screens;
    if (screens.empty())
    {
        stats.mainScreen = true;
        stats.refreshHz = refreshRate(trace);
        double fastest = 0;
        if (const std::string* hz = trace.setting("display_max_hz")) std::from_chars(hz->data(), hz->data() + hz->size(), fastest);
        if (fastest > 0 && fastest <= 2000) stats.fastestHz = fastest;
        return;
    }
    const Screen* own = screenOf(trace, process);
    auto common = [&](uint32_t Screen::* rate) {
        const uint32_t hz = (own ? *own : screens[0]).*rate;
        const bool sure = own || std::ranges::all_of(screens, [&](const Screen& s) { return s.*rate == hz; });
        return hz && sure ? std::optional<double>(hz) : std::nullopt;
    };
    stats.refreshHz = common(&Screen::hz);
    stats.fastestHz = common(&Screen::mostHz);
}
}

FrameStats frameStats(const Trace& trace, const FrameSeries& series, int64_t t0, int64_t t1)
{
    FrameStats stats;
    addScreen(trace, series.process, stats);
    std::vector<const FrameFacts*> counted;
    std::vector<double> times, cpu, gpu, latency, input, motion;
    std::array<std::vector<double>, (size_t)GamePart::Count> parts;
    std::array<std::vector<double>, (size_t)GpuTask::Count> tasks;
    double changes = 0;
    size_t steps = 0;
    const FrameFacts* previous = nullptr;
    for (const FrameFacts& frame : series.frames)
    {
        if (frame.window.t1 < t0 || frame.window.t1 > t1) continue;
        const GameFrame& source = trace.graphics.frames[frame.window.frame];
        addMode(stats.modes, frame, source.mode);
        if (!frame.counts())
        {
            ++(frame.window.verdict == FrameVerdict::Away ? stats.away : stats.gaps);
            previous = nullptr;
            continue;
        }
        counted.push_back(&frame);
        times.push_back(trace.ms(frame.time()));
        stats.stutters += frame.window.verdict == FrameVerdict::Slow;
        if (previous) changes += std::abs(trace.ms(frame.time() - previous->time())), ++steps;
        previous = &frame;
        if (frame.cpuBusy >= 0) cpu.push_back(trace.ms(frame.cpuBusy));
        if (frame.gpuBusy >= 0) gpu.push_back(trace.ms(frame.gpuBusy)), stats.gpuAtMost |= frame.gpuAtMost;
        if (frame.latency >= 0) latency.push_back(trace.ms(frame.latency));
        if (frame.input >= 0) input.push_back(trace.ms(frame.input));
        if (frame.motionError >= 0) motion.push_back(trace.ms(frame.motionError));
        for (size_t i = 0; i < parts.size(); ++i) if (frame.parts[i] >= 0) parts[i].push_back(trace.ms(frame.parts[i]));
        for (size_t i = 0; i < tasks.size(); ++i) if (frame.gpuTasks[i] >= 0) tasks[i].push_back(trace.ms(frame.gpuTasks[i]));
        stats.dropped += source.dropped;
        stats.displayKnown += source.dropped || source.shown;
        stats.syncKnown += source.syncInterval >= 0;
        stats.synced += source.syncInterval > 0;
        stats.ignored += source.syncInterval > 0 && source.dropped;
        stats.tearing += source.tearing;
    }
    stats.frames = times.size();
    if (times.empty()) return stats;

    stats.time = spreadOf(times);
    stats.distribution = distributionOf(times, stats.time);
    const double total = stats.time.average * (double)times.size();
    stats.seconds = total / 1000;
    stats.averageFps = 1000 / stats.time.average;
    stats.low1 = lowFps(times, 0.01);
    stats.low01 = lowFps(times, 0.001);
    if (steps) stats.variation = changes / (double)steps;
    for (int fps : kSlowerThan)
    {
        SlowShare share{ .fps = fps };
        for (double time : times) if (time > 1000.0 / fps + kToleranceMs) ++share.frames, share.time += time / total;
        stats.slower.push_back(share);
    }
    stats.cpu = spreadOf(std::move(cpu));
    stats.gpu = spreadOf(std::move(gpu));
    stats.latency = spreadOf(std::move(latency));
    stats.input = spreadOf(std::move(input));
    stats.motion = spreadOf(std::move(motion));
    for (size_t i = 0; i < parts.size(); ++i) stats.parts[i] = spreadOf(std::move(parts[i]));
    for (size_t i = 0; i < tasks.size(); ++i) stats.gpuTasks[i] = spreadOf(std::move(tasks[i]));
    if (series.limitsKnown) stats.limit = judgeLimit(counted, stats.time.median * (double)trace.frequency / 1000);
    return stats;
}

SeenCheck checkSeen(const Trace& trace, const FrameSeries& series, const FrameStats& stats)
{
    constexpr double kWorthSaying = 0.05, kHidden = 0.95, kFaster = 1.05, kFull = 0.9, kLongMs = 1000;
    SeenCheck check{ .lost = stats.dropped, .known = stats.displayKnown };
    if (!check.known || check.known * 2 < stats.frames) return check;
    check.seen = Seen::Shown;
    if (check.share() < kWorthSaying) return check;

    double stretch = 0;
    const auto end = [&] { if (stretch >= kLongMs) check.hiddenSeconds += stretch / 1000; stretch = 0; };
    for (const FrameFacts& frame : series.frames)
    {
        if (!frame.counts()) continue;
        if (!trace.graphics.frames[frame.window.frame].dropped) end();
        else stretch += trace.ms(frame.time());
    }
    end();
    // Judged by time and not by the share of frames: at 1400 FPS, a 60 Hz screen skips 96% of them and still shows the game all the time.
    if (check.lost == check.known || check.hiddenSeconds >= kHidden * stats.seconds) check.seen = Seen::Hidden;
    else if (check.hiddenSeconds >= kWorthSaying * stats.seconds) check.seen = Seen::PartlyHidden;
    else if (stats.refreshHz && stats.averageFps > kFaster * *stats.refreshHz && stats.averageFps * (1 - check.share()) >= kFull * *stats.refreshHz) check.seen = Seen::Surplus;
    else check.seen = Seen::Uneven;
    return check;
}
}

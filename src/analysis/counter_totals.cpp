#include "analysis/counter_totals.h"
#include "analysis/cpu_usage.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr double kMinCounted = 0.8;         // share of the running time
constexpr size_t kStopCheckEvery = 65536, kFramesPerStopCheck = 1024;

// The totals of a CPU at any instant. It remembers its position, so asking in order is cheap.
class Curve
{
public:
    Curve(const CpuCounters& cpu, size_t columns) : cpu_(cpu), columns_(columns) {}

    // The row at `time`, interpolated between readings and clamped to the first and the last.
    std::array<double, kMaxCounters + 1> at(int64_t time)
    {
        const auto& times = cpu_.times;
        seek(time);
        std::array<double, kMaxCounters + 1> row{};
        const uint64_t* from = cpu_.totals.data() + at_ * columns_;
        const bool last = at_ + 1 >= times.size() || time <= times[at_];
        const double part = last ? 0 : (double)(time - times[at_]) / (double)(times[at_ + 1] - times[at_]);
        for (size_t i = 0; i < columns_; ++i) row[i] = (double)from[i] + (last ? 0 : part * (double)(from[columns_ + i] - from[i]));
        return row;
    }
    bool empty() const { return cpu_.times.size() < 2; }

private:
    void seek(int64_t time)
    {
        constexpr size_t kNear = 8;
        const auto& times = cpu_.times;
        if (times[at_] <= time)
            for (size_t steps = 0; steps < kNear; ++steps, ++at_)
                if (at_ + 1 >= times.size() || times[at_ + 1] > time) return;
        const auto next = std::ranges::upper_bound(times, time);
        at_ = next == times.begin() ? 0 : (size_t)(next - times.begin()) - 1;
    }

    const CpuCounters& cpu_;
    size_t columns_;
    size_t at_ = 0;
};

CounterTotals between(Curve& curve, size_t counters, int64_t t0, int64_t t1)
{
    CounterTotals totals;
    totals.ticks = (double)std::max<int64_t>(t1 - t0, 0);
    if (curve.empty() || t1 <= t0) return totals;
    const auto from = curve.at(t0), to = curve.at(t1);
    totals.counted = to[0] - from[0];
    for (size_t i = 0; i < counters; ++i) totals.counts[i] = to[i + 1] - from[i + 1];
    return totals;
}

// Interrupts run on top of a thread, and nothing separates their counts from its own. They are assumed
// to work at the same pace, so the time and the counts change but not the ratios.
CounterTotals without(CounterTotals totals, double interrupted)
{
    return totals.ticks > 0 ? totals.scaled(std::max(0.0, 1 - interrupted / totals.ticks)) : totals;
}

bool isIdle(const Trace& trace, uint32_t thread)
{
    return trace.processes[trace.threads[thread].process].pid == kIdlePid;
}
}

CounterTotals& CounterTotals::operator+=(const CounterTotals& other)
{
    ticks += other.ticks;
    counted += other.counted;
    for (size_t i = 0; i < counts.size(); ++i) counts[i] += other.counts[i];
    return *this;
}

CounterTotals CounterTotals::scaled(double factor) const
{
    CounterTotals out = *this;
    out.ticks *= factor;
    out.counted *= factor;
    for (double& count : out.counts) count *= factor;
    return out;
}

double perThousand(const CounterTotals& totals, const CounterRoles& roles, size_t counter)
{
    const double instructions = roles.instructions < 0 ? 0 : totals.counts[(size_t)roles.instructions];
    return instructions > 0 && counter < totals.counts.size() ? 1000 * totals.counts[counter] / instructions : 0;
}

std::optional<WorkFigures> figuresOf(const Trace& trace, const CounterTotals& totals)
{
    const CounterRoles roles = rolesOf(trace.counters.names);
    if (roles.cycles < 0 || roles.instructions < 0 || totals.ticks <= 0 || totals.counted < kMinCounted * totals.ticks) return {};
    const double cycles = totals.counts[(size_t)roles.cycles], instructions = totals.counts[(size_t)roles.instructions];
    WorkFigures figures;
    figures.ghz = cycles * (double)trace.frequency / totals.counted / 1e9;
    if (cycles <= 0 || instructions <= 0) return {};
    figures.instructions = instructions * totals.ticks / totals.counted;
    figures.cycles = cycles * totals.ticks / totals.counted;
    figures.perCycle = instructions / cycles;
    if (roles.cacheMisses >= 0) figures.cacheMisses = perThousand(totals, roles, (size_t)roles.cacheMisses);
    if (roles.branchMisses >= 0) figures.branchMisses = perThousand(totals, roles, (size_t)roles.branchMisses);
    return figures;
}

CounterMeter::CounterMeter(const Trace& trace) : trace_(trace), interrupts_(trace.counters.cpus.size())
{
    for (const Interrupt& interrupt : trace.interrupts)
    {
        if (interrupt.cpu >= interrupts_.size()) continue;
        Interrupts& cpu = interrupts_[interrupt.cpu];
        // Each one is logged when it ends, so they are in order.
        cpu.sums.push_back((cpu.sums.empty() ? 0 : cpu.sums.back()) + interrupt.t1 - interrupt.t0 - interrupt.nested);
        cpu.ends.push_back(cpu.ends.empty() ? interrupt.t1 : std::max(cpu.ends.back(), interrupt.t1));
    }
}

double CounterMeter::interrupted(uint32_t cpu, int64_t t0, int64_t t1) const
{
    // No context switch happens inside an interrupt. Only the ends of a range can fall inside one, and
    // then it does not matter on which side it is counted.
    const Interrupts& own = interrupts_[cpu];
    auto until = [&](int64_t time) {
        const size_t count = (size_t)(std::ranges::upper_bound(own.ends, time) - own.ends.begin());
        return count ? own.sums[count - 1] : 0;
    };
    return (double)std::min(until(t1) - until(t0), t1 - t0);
}

CounterTotals CounterMeter::onCpu(uint32_t cpu, int64_t t0, int64_t t1) const
{
    if (cpu >= trace_.counters.cpus.size() || !trace_.counters.recorded()) return { .ticks = (double)std::max<int64_t>(t1 - t0, 0) };
    Curve curve(trace_.counters.cpus[cpu], trace_.counters.columns());
    return without(between(curve, trace_.counters.names.size(), t0, t1), interrupted(cpu, t0, t1));
}

CounterTotals CounterMeter::ofThread(uint32_t thread, TickRange range) const
{
    const Schedule& schedule = trace_.schedule;
    const auto runs = schedule.ofThread(thread);
    CounterTotals totals;
    for (auto it = std::ranges::partition_point(runs, [&](uint32_t i) { return schedule.runs[i].t1 <= range.t0; }); it != runs.end(); ++it)
    {
        const Run& run = schedule.runs[*it];
        if (run.t0 >= range.t1) break;
        totals += onCpu(run.cpu, std::max(run.t0, range.t0), std::min(run.t1, range.t1));
    }
    return totals;
}

CounterUsage counterUsage(const Trace& trace, TickRange range, std::optional<uint32_t> only, std::stop_token stop)
{
    CounterUsage usage{ std::vector<CounterTotals>(trace.threads.size()), std::vector<CounterTotals>(trace.cpus) };
    const Counters& counters = trace.counters;
    if (!counters.recorded()) return usage;

    // The interrupts and the runs of a CPU are both in order, so one pass over each is enough.
    std::vector<std::vector<const Interrupt*>> interrupts(trace.cpus);
    for (const Interrupt& interrupt : trace.interrupts)
        if (interrupt.cpu < trace.cpus && interrupt.t1 > range.t0 && interrupt.t0 < range.t1) interrupts[interrupt.cpu].push_back(&interrupt);
    size_t seen = 0;
    for (uint32_t cpu = 0; cpu < trace.cpus && cpu < counters.cpus.size(); ++cpu)
    {
        Curve curve(counters.cpus[cpu], counters.columns());
        auto interrupt = interrupts[cpu].begin();
        for (const Run& run : trace.schedule.ofCpu(cpu))
        {
            if (++seen % kStopCheckEvery == 0 && stop.stop_requested()) return usage;
            const int64_t t0 = std::max(run.t0, range.t0), t1 = std::min(run.t1, range.t1);
            if (t1 <= t0) continue;
            double inside = 0;
            for (; interrupt != interrupts[cpu].end() && (*interrupt)->t1 <= t1; ++interrupt)
                if ((*interrupt)->t1 > t0) inside += (double)((*interrupt)->t1 - (*interrupt)->t0 - (*interrupt)->nested);
            if (isIdle(trace, run.thread)) continue;
            const CounterTotals totals = without(between(curve, counters.names.size(), t0, t1), std::min(inside, (double)(t1 - t0)));
            usage.cpus[cpu] += totals;
            if (!only || *only == cpu) usage.threads[run.thread] += totals;
        }
    }
    return usage;
}

std::optional<GameWork> gameWork(const Trace& trace, uint32_t process, TickRange range)
{
    if (!trace.counters.recorded()) return {};
    GameWork work;
    TickRange presenting{ INT64_MAX, INT64_MIN };
    for (const GameFrame& frame : trace.graphics.frames)
    {
        if (frame.process != process || frame.presentStart < range.t0 || frame.presentStart >= range.t1) continue;
        presenting = { std::min(presenting.t0, frame.presentStart), std::max(presenting.t1, frame.presentStart) };
        ++work.frames;
    }
    if (work.frames < 2) return {};
    --work.frames;          // n presents delimit n - 1 frames
    const CounterMeter meter(trace);
    CounterTotals totals;
    for (uint32_t i = 0; i < trace.threads.size(); ++i)
        if (trace.threads[i].process == process) totals += meter.ofThread(i, presenting);
    const std::optional<WorkFigures> figures = figuresOf(trace, totals);
    if (!figures) return {};
    work.total = *figures;
    work.instructionsPerFrame = figures->instructions / (double)work.frames;
    return work;
}

std::vector<std::optional<WorkFigures>> frameWork(const Trace& trace, uint32_t process, TickRange range, std::stop_token stop)
{
    std::vector<std::optional<WorkFigures>> work(trace.graphics.frames.size());
    if (!trace.counters.recorded()) return work;
    const CounterMeter meter(trace);
    for (size_t i = 0; i < work.size(); ++i)
    {
        if (i % kFramesPerStopCheck == 0 && stop.stop_requested()) return work;
        const GameFrame& frame = trace.graphics.frames[i];
        const int64_t end = frame.presentEnd ? frame.presentEnd : frame.presentStart;
        if (frame.process == process && frame.presentStart >= range.t0 && frame.presentStart < range.t1 && frame.cpuStart && end > frame.cpuStart) work[i] = figuresOf(trace, meter.ofThread(frame.thread, { frame.cpuStart, end }));
    }
    return work;
}
}

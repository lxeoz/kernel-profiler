#include "gui/views/hardware_data.h"
#include "analysis/program_choice.h"

#include <algorithm>

namespace kprof::gui
{
namespace
{
WorkRow rowOf(const Trace& trace, uint32_t index, const CounterTotals& totals)
{
    return { index, totals.ticks, figuresOf(trace, totals), totals };
}

double median(const std::vector<FrameWorkRow>& frames, double WorkFigures::*figure)
{
    std::vector<double> values;
    for (const FrameWorkRow& frame : frames) values.push_back(frame.figures.*figure);
    if (values.empty()) return 0;
    const auto middle = values.begin() + (ptrdiff_t)(values.size() / 2);
    std::ranges::nth_element(values, middle);
    return *middle;
}

std::vector<uint32_t> eventsIn(const Trace& trace, const Scope& scope)
{
    std::vector<uint32_t> out;
    const TimeRange limits = eventLimits(trace, scope.range);
    for (uint32_t i = 0; i < trace.counters.samples.size(); ++i)
    {
        const CounterSample& sample = trace.counters.samples[i];
        if (sample.time < limits.t0 || sample.time >= limits.t1 || (scope.cpu && sample.cpu != *scope.cpu)) continue;
        if (scope.thread && sample.thread != *scope.thread) continue;
        if (scope.process && trace.threads[sample.thread].process != *scope.process) continue;
        out.push_back(i);
    }
    return out;
}

void addFrames(HardwareData& out, const Trace& trace, std::stop_token stop)
{
    if (out.scope.process) out.presenter = *out.scope.process;
    else if (auto process = presentingProcess(trace)) out.presenter = *process;
    else return;
    const TimeRange limits = eventLimits(trace, out.scope.range);
    const auto work = frameWork(trace, out.presenter, { limits.t0, limits.t1 }, stop);
    for (uint32_t i = 0; i < work.size(); ++i)
    {
        const GameFrame& frame = trace.graphics.frames[i];
        if (work[i]) out.frames.push_back({ i, frame.presentStart - frame.cpuStart, *work[i] });
    }
    for (auto figure : { &WorkFigures::instructions, &WorkFigures::cycles, &WorkFigures::perCycle, &WorkFigures::ghz })
        out.usualFrame.*figure = median(out.frames, figure);
}
}

HardwareData calculateHardware(const AnalysisContext& c, const Scope& scope, std::stop_token stop)
{
    const Trace& trace = c.trace();
    HardwareData out{ .scope = scope };
    const CounterUsage usage = counterUsage(trace, { scope.range.t0, scope.range.t1 }, scope.cpu, stop);

    std::vector<CounterTotals> processes(trace.processes.size());
    for (uint32_t i = 0; i < usage.threads.size(); ++i)
    {
        const CounterTotals& thread = usage.threads[i];
        const uint32_t process = trace.threads[i].process;
        if (thread.ticks <= 0) continue;
        processes[process] += thread;
        if (scope.process == process) out.owners.push_back(rowOf(trace, i, thread));
        if (scope.thread ? *scope.thread == i : !scope.process || *scope.process == process) out.total += thread;
    }
    if (!scope.process)
        for (uint32_t i = 0; i < processes.size(); ++i)
            if (processes[i].ticks > 0) out.owners.push_back(rowOf(trace, i, processes[i]));
    for (uint32_t i = 0; i < usage.cpus.size(); ++i) out.cpus.push_back(rowOf(trace, i, usage.cpus[i]));
    out.figures = figuresOf(trace, out.total);

    const std::vector<uint32_t> events = eventsIn(trace, scope), samples = samplesIn(trace, scope, stop);
    out.events = events.size();
    out.cpuSamples = samples.size();
    out.code = eventCosts(trace, events, samples, c.names(), stop);
    addFrames(out, trace, stop);
    return out;
}
}

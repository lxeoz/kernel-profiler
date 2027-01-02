#include "analysis/interrupt_impact.h"
#include "analysis/program_choice.h"

#include <algorithm>
#include <map>
#include <unordered_map>

namespace kprof
{
FrameInterrupts interruptImpact(const Trace& trace, const ImpactScope& scope, FrameNamer& namer, std::stop_token stop)
{
    FrameInterrupts result;
    if (trace.schedule.runs.empty()) return result;     // there is no way to know what the frames were waiting for
    // By name and not by address, like the other figures of a routine.
    std::map<std::pair<std::string, bool>, InterruptImpact> sums;
    WakeChainWalker walker(trace, &namer);
    FrameBlameOptions options;
    options.process = scope.process;
    const uint64_t swapChain = scope.swapChain ? *scope.swapChain : mainSwapChain(trace, scope.process);
    for (const FrameSequence& sequence : judgeFrames(trace, options))
    {
        if (sequence.swapChain != swapChain) continue;
        for (const FrameWindow& window : sequence.frames)
        {
            const int64_t t0 = std::max(window.t0, scope.t0), t1 = std::min(window.t1, scope.t1);
            if (t1 <= t0 || isLeftOut(window.verdict)) continue;
            if (stop.stop_requested()) return {};
            ++result.frames;
            result.time += t1 - t0;
            std::unordered_map<InterruptImpact*, int64_t> here;
            // The whole frame is followed even if only a part of it counts, because what it waited for is known from its end.
            for (const ChainSegment& segment : walker.walk(trace.graphics.frames[window.frame].thread, window.t0, window.t1).segments)
            {
                if (segment.kind != SegmentKind::Interrupt || segment.interrupt >= trace.interrupts.size()) continue;
                const Interrupt& interrupt = trace.interrupts[segment.interrupt];
                const int64_t ticks = std::min(segment.t1, t1) - std::max(segment.t0, t0);
                if (ticks > 0 && (!scope.cpu || interrupt.cpu == *scope.cpu)) here[&sums[{ namer.name(interrupt.routine), interrupt.isr }]] += ticks;
            }
            for (const auto& [impact, ticks] : here)
            {
                impact->total += ticks;
                result.taken += ticks;
                ++impact->frames;
                if (ticks > impact->worst) impact->worst = ticks, impact->worstFrame = window.frame;
            }
        }
    }
    for (auto& [key, impact] : sums)
    {
        impact.routine = key.first;
        impact.isr = key.second;
        result.routines.push_back(std::move(impact));
    }
    std::ranges::stable_sort(result.routines, std::greater{}, &InterruptImpact::total);
    return result;
}

uint32_t mainPresenter(const Trace& trace)
{
    for (const ProgramFrames& program : choosePrograms(trace).programs)
        if (program.kind != ProgramKind::Compositor) return program.process;
    return kNoIndex;
}
}

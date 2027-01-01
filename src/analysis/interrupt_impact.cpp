#include "analysis/interrupt_impact.h"
#include "analysis/program_choice.h"

#include <algorithm>
#include <map>
#include <unordered_map>

namespace kprof
{
FrameInterrupts interruptImpact(const Trace& trace, uint32_t process, int64_t t0, int64_t t1, FrameNamer& namer, std::stop_token stop)
{
    FrameInterrupts result;
    if (trace.schedule.runs.empty()) return result;     // there is no way to know what the frames were waiting for
    // By name and not by address, like the other figures of a routine.
    std::map<std::pair<std::string, bool>, InterruptImpact> sums;
    WakeChainWalker walker(trace, &namer);
    FrameBlameOptions options;
    options.process = process;
    for (const FrameSequence& sequence : judgeFrames(trace, options))
        for (const FrameWindow& window : sequence.frames)
        {
            if (window.t1 <= window.t0 || window.t1 < t0 || window.t1 > t1 || isGap(window.verdict)) continue;
            if (stop.stop_requested()) return {};
            ++result.frames;
            result.time += window.t1 - window.t0;
            std::unordered_map<InterruptImpact*, int64_t> here;
            for (const ChainSegment& segment : walker.walk(trace.graphics.frames[window.frame].thread, window.t0, window.t1).segments)
            {
                if (segment.kind != SegmentKind::Interrupt || segment.interrupt >= trace.interrupts.size()) continue;
                const Interrupt& interrupt = trace.interrupts[segment.interrupt];
                here[&sums[{ namer.name(interrupt.routine), interrupt.isr }]] += segment.t1 - segment.t0;
            }
            for (const auto& [impact, ticks] : here)
            {
                impact->total += ticks;
                ++impact->frames;
                if (ticks > impact->worst) impact->worst = ticks, impact->worstFrame = window.frame;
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

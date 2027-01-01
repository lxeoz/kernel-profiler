#include "analysis/module_choice.h"
#include "analysis/function_costs.h"
#include "analysis/interrupt_costs.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace kprof
{
namespace
{
constexpr double kMinRatio = 0.005;     // of the samples or of the waits
constexpr double kMinExcess = 0.05;     // of what the frame was late; smaller causes are not explained in detail
}

std::unordered_set<uint32_t> diagnosisModules(const Trace& trace)
{
    std::unordered_set<uint32_t> modules = interruptModules(trace);
    if (trace.schedule.wakes.empty()) return modules;
    for (uint32_t i = 0; i < trace.modules.size(); ++i)
        if (isKernel(trace.modules[i])) modules.insert(i);
    return modules;
}

std::vector<uint32_t> modulesToSymbolize(const Trace& trace, std::span<const ProcessUsage* const> processes)
{
    std::vector<uint32_t> out;
    std::unordered_set<uint32_t> seen;
    // Sorted within each group so that two loads of the same trace behave the same.
    auto add = [&](const std::unordered_set<uint32_t>& modules) {
        size_t first = out.size();
        for (uint32_t module : modules)
            if (seen.insert(module).second) out.push_back(module);
        std::sort(out.begin() + (ptrdiff_t)first, out.end());
    };
    add(diagnosisModules(trace));
    for (const ProcessUsage* process : processes) add(relevantModules(trace, process->samples, kMinRatio));
    return out;
}

std::vector<uint32_t> waitingModules(const Trace& trace, const ProcessUsage& process)
{
    std::unordered_map<uint32_t, uint32_t> runsByModule;
    size_t total = 0;
    std::vector<uint32_t> inStack;
    for (uint32_t thread : process.threads)
        for (uint32_t index : trace.schedule.ofThread(thread))
        {
            int32_t stack = trace.schedule.runs[index].stack;
            if (stack < 0) continue;
            ++total;
            inStack.clear();
            for (Frame frame : trace.stacks[(size_t)stack])
                if (uint32_t module = frameModule(frame); module != kNoModule && !std::ranges::contains(inStack, module)) inStack.push_back(module);
            for (uint32_t module : inStack) ++runsByModule[module];
        }

    std::vector<uint32_t> out;
    for (auto [module, runs] : runsByModule)
        if ((double)runs >= kMinRatio * (double)total) out.push_back(module);
    std::ranges::sort(out);
    return out;
}

std::unordered_set<uint32_t> causeModules(const Trace& trace, const FrameBlame& blame)
{
    std::unordered_set<uint32_t> modules;
    for (const SequenceBlame& s : blame.sequences)
        for (const SlowFrame& slow : s.slow)
            for (const FrameCause& cause : slow.causes)
            {
                if ((double)cause.excess < kMinExcess * (double)slow.excess) continue;
                for (uint32_t sample : causeSamples(trace, slow, cause))
                    if (uint32_t module = frameModule(trace.samples[sample].ip); module != kNoModule) modules.insert(module);
            }
    return modules;
}
}

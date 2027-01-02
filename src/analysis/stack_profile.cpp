#include "analysis/stack_profile.h"
#include "analysis/cpu_usage.h"
#include "analysis/frame_blame.h"
#include "analysis/pc_use.h"
#include "analysis/program_choice.h"
#include "base/text.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace kprof
{
namespace
{
constexpr size_t kEnoughToMeasure = 2000;       // samples; with fewer, chance affects the measured rate too much
constexpr double kMostOff = 0.15;               // from the requested rate; a larger difference means that the data is wrong
constexpr double kSampled = 0.5;                // least sampled share of the running time; the work of a virtual machine is not sampled

bool idle(const Trace& trace, const Sample& sample)
{
    return !sample.inInterrupt && trace.processes[trace.threads[sample.thread].process].pid == kIdlePid;
}

double timePerSample(const Trace& trace)
{
    if (trace.mixedIntervals || !trace.interval100ns || trace.frequency <= 0) return 0;
    const double asked = trace.sampleMs();
    const CpuUsage usage = analyzeCpuUsage(trace);
    if (usage.estimated) return asked;
    int64_t running = 0;
    size_t samples = 0;
    for (const ProcessUsage& process : usage.processes)
    {
        if (process.sampledRatio(trace) < kSampled) continue;
        running += process.running;
        samples += process.samples.size();
    }
    if (samples < kEnoughToMeasure) return asked;
    const double measured = trace.ms(running) / (double)samples;
    return std::abs(measured / asked - 1) <= kMostOff ? measured : asked;
}

std::vector<StackProfile::Module> modulesIn(const Trace& trace, std::span<const uint32_t> samples)
{
    std::vector<bool> used(trace.modules.size()), seen(trace.stacks.size());
    auto add = [&](Frame frame) { if (frameModule(frame) < used.size()) used[frameModule(frame)] = true; };
    for (uint32_t index : samples)
    {
        const Sample& sample = trace.samples[index];
        add(sample.ip);
        for (int32_t stack : { sample.kernelStack, sample.userStack })
        {
            if (stack < 0 || (size_t)stack >= seen.size() || seen[stack]) continue;
            seen[stack] = true;
            for (Frame frame : trace.stacks[stack]) add(frame);
        }
    }
    std::set<StackProfile::Module> modules;
    for (size_t i = 0; i < used.size(); ++i)
        if (used[i]) modules.insert({ narrow(fileNameOf(trace.modules[i].path)), trace.modules[i].timeDateStamp, trace.modules[i].size });
    return { modules.begin(), modules.end() };
}

std::vector<StackProfile::Drawing> drawingIn(const Trace& trace)
{
    const ProgramChoice programs = choosePrograms(trace);
    const std::vector<FrameSequence> sequences = judgeFrames(trace, { .programs = &programs });
    std::vector<StackProfile::Drawing> out;
    for (const ProgramFrames& program : programs.programs)
    {
        const uint64_t chain = mainSwapChain(trace, program.process);
        const auto sequence = std::ranges::find_if(sequences, [&](const FrameSequence& s) { return s.process == program.process && s.swapChain == chain; });
        if (sequence == sequences.end()) continue;
        StackProfile::Drawing drawing{ .process = program.process, .couldBeGame = program.couldBeGame(), .generation = detectFrameGeneration(trace, program.process) };
        int64_t covered = INT64_MIN;
        for (const FrameWindow& window : sequence->frames)
        {
            if (window.t1 <= window.t0 || isLeftOut(window.verdict) || window.t0 < covered) continue;
            drawing.frames.push_back({ window.t0, covered = window.t1 });
            drawing.thread = trace.graphics.frames[window.frame].thread;
        }
        if (!drawing.frames.empty()) out.push_back(std::move(drawing));
    }
    return out;
}
}

const StackProfile::Drawing* StackProfile::game() const { return drawing.empty() || !drawing[0].couldBeGame ? nullptr : &drawing[0]; }

const StackProfile::Drawing* StackProfile::drawingOf(uint32_t process) const
{
    const auto found = std::ranges::find(drawing, process, &Drawing::process);
    return found == drawing.end() ? nullptr : &*found;
}

StackProfile profileStacks(const Trace& trace, FrameNamer& namer, std::stop_token stop)
{
    StackProfile profile{ .environment = trace.environment, .frequency = trace.frequency, .start = trace.start, .end = trace.end, .startedAt = trace.startedAt,
        .msPerSample = timePerSample(trace), .eventsLost = trace.eventsLost, .buffersLost = trace.buffersLost, .fileEnd = trace.fileEnd };
    for (const Process& process : trace.processes) profile.processes.push_back({ process.name, process.pid });
    for (const Thread& thread : trace.threads) profile.threads.push_back({ thread.name, thread.tid, thread.process });

    std::vector<uint32_t> samples, leaves;
    for (uint32_t i = 0; i < trace.samples.size(); ++i)
        if (!idle(trace, trace.samples[i])) samples.push_back(i);
    if (stop.stop_requested()) return profile;
    profile.modules = modulesIn(trace, samples);
    profile.tree = sampleCallTree(trace, samples, namer, CallOrder::Callees, &leaves);
    if (stop.stop_requested()) return profile;

    auto hasFrames = [&](int32_t stack) { return stack >= 0 && (size_t)stack < trace.stacks.size() && !trace.stacks[stack].empty(); };
    profile.samples.reserve(samples.size());
    for (size_t i = 0; i < samples.size(); ++i)
    {
        const Sample& sample = trace.samples[samples[i]];
        profile.samples.push_back({ sample.time, sample.thread, leaves[i], sample.cpu, hasFrames(sample.kernelStack) || hasFrames(sample.userStack) });
    }
    std::ranges::stable_sort(profile.samples, {}, &StackProfile::Sample::time);
    profile.drawing = drawingIn(trace);
    profile.environment = pcSettings(trace, profile.game() ? profile.game()->process : kNoIndex);
    return profile;
}
}

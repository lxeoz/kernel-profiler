#include "analysis/pipeline_use.h"
#include "analysis/formatters.h"

#include <algorithm>
#include <format>
#include <set>
#include <utility>

namespace kprof
{
PipelineIndex::PipelineIndex(const Trace& trace) : trace_(trace)
{
    const std::vector<PipelineBuild>& builds = trace.pipelines.builds;
    if (builds.empty()) return;
    threads_.resize(trace.threads.size());
    for (uint32_t i = 0; i < builds.size(); ++i)
    {
        if (builds[i].thread >= threads_.size()) continue;
        std::vector<Entry>& entries = threads_[builds[i].thread];
        entries.push_back({ i, entries.empty() ? builds[i].t1 : std::max(entries.back().reached, builds[i].t1) });
    }
}

int64_t PipelineIndex::inside(const WakeChain& chain, const ChainSegment& segment, std::vector<uint32_t>& builds) const
{
    if (empty()) return 0;
    std::vector<std::pair<int64_t, int64_t>> found;
    for (uint32_t hop = segment.hop; hop < chain.hops.size(); hop = chain.hops[hop].parent)
    {
        const uint32_t thread = chain.hops[hop].thread;
        if (thread >= threads_.size()) continue;
        const std::vector<Entry>& entries = threads_[thread];
        for (auto entry = std::ranges::upper_bound(entries, segment.t0, {}, &Entry::reached); entry != entries.end(); ++entry)
        {
            const PipelineBuild& build = trace_.pipelines.builds[entry->build];
            if (build.t0 >= segment.t1) break;
            const int64_t t0 = std::max(build.t0, segment.t0), t1 = std::min(build.t1, segment.t1);
            if (t0 >= t1) continue;
            found.emplace_back(t0, t1);
            builds.push_back(entry->build);
        }
    }
    std::ranges::sort(found);
    int64_t total = 0, reached = segment.t0;
    for (const auto& [t0, t1] : found)
    {
        total += std::max<int64_t>(0, t1 - std::max(t0, reached));
        reached = std::max(reached, t1);
    }
    return total;
}

PipelineTotals pipelineTotals(const Trace& trace, const SequenceBlame& blame)
{
    PipelineTotals totals;
    for (const PipelineBuild& build : trace.pipelines.builds)
    {
        if (build.process != blame.sequence.process) continue;
        ++totals.count;
        totals.cached += build.fromCache();
        totals.time += build.t1 - build.t0;
        totals.longest = std::max(totals.longest, build.t1 - build.t0);
    }
    std::set<uint32_t> held;
    for (const SlowFrame& slow : blame.slow)
        for (const FrameCause& cause : slow.causes)
            if (!cause.induced && cause.extraInPipelines > 0) held.insert(cause.pipelines.begin(), cause.pipelines.end());
    totals.inSlowFrames = held.size();
    return totals;
}

std::string pipelinesText(const Trace& trace, const PipelineTotals& totals)
{
    if (!totals.count) return "The game created no pipelines of Direct3D 12 while recording.";
    std::string text = totals.count == 1 ? std::format("The game created one pipeline of Direct3D 12, which took {}.", timeText(trace, totals.time))
        : std::format("The game created {} of Direct3D 12, which took {} added up. The longest took {}.", countText(totals.count, "pipeline", "pipelines"), timeText(trace, totals.time), timeText(trace, totals.longest));
    if (totals.cached == totals.count) text += totals.count == 1 ? " Its shaders were already compiled." : " The shaders of all of them were already compiled.";
    else if (totals.cached) text += std::format(" The shaders of {} of them were already compiled.", totals.cached);
    if (totals.count == 1) text += totals.inSlowFrames ? " It held up a slow frame." : " It held up no slow frame.";
    else if (totals.inSlowFrames) text += std::format(" {} of them held up slow frames.", totals.inSlowFrames);
    else text += " None of them held up a slow frame.";
    return text;
}

std::string missingPipelinesText(const Trace& trace)
{
    const Pipelines& pipelines = trace.pipelines;
    std::string text;
    if (pipelines.unpaired) text = pipelines.unpaired == 1 ? std::string("One call has no start or no end in the capture and was left out.")
        : std::format("{} calls have no start or no end in the capture and were left out.", pipelines.unpaired);
    if (!pipelines.unknown) return text;
    return text + (text.empty() ? "" : " ") + (pipelines.unknown == 1 ? std::string("One event is in a format of Direct3D 12 that this version does not know.")
        : std::format("{} events are in a format of Direct3D 12 that this version does not know.", pipelines.unknown));
}

std::string creatingText(const Trace& trace, size_t builds, bool cached, int64_t inside, int64_t excess)
{
    const std::string part = timeText(trace, inside), whole = timeText(trace, excess);
    if (builds == 1)
        return cached ? std::format("Direct3D 12 was creating a pipeline whose shaders were already compiled during {} of the extra {}.", part, whole)
            : std::format("Direct3D 12 was creating a pipeline during {} of the extra {}.", part, whole);
    return cached ? std::format("Direct3D 12 was creating {} pipelines whose shaders were already compiled during {} of the extra {}.", builds, part, whole)
        : std::format("Direct3D 12 was creating {} pipelines during {} of the extra {}.", builds, part, whole);
}

std::string_view pipelineCallText(PipelineCall call)
{
    switch (call)
    {
    case PipelineCall::Pipeline:         return "Creating a pipeline";
    case PipelineCall::StateObject:      return "Creating a state object, as ray tracing uses";
    case PipelineCall::AddToStateObject: return "Adding to a state object, as ray tracing uses";
    }
    return "Creating a pipeline";
}

std::string cacheText(const PipelineBuild& build)
{
    if (!build.lookups) return "Direct3D did not say whether its shaders were already compiled.";
    if (build.fromCache()) return "Its shaders were already compiled.";
    return build.hits ? std::format("{} of the {} parts of its shaders were already compiled.", build.hits, build.lookups) : std::string("Its shaders had to be compiled.");
}
}

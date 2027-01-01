#pragma once
#include "analysis/frame_blame.h"

#include <string>
#include <vector>

// The Direct3D 12 pipelines that were created: how long they held up each thread, and their wording.
namespace kprof
{
// Finds pipelines by thread and time. The trace must outlive it.
class PipelineIndex
{
public:
    explicit PipelineIndex(const Trace& trace);

    bool empty() const { return trace_.pipelines.builds.empty(); }
    // How much of a segment passed inside calls that create pipelines. They can come from its own thread or from one
    // that was waiting for it, because the driver compiles in threads of its own. The calls are appended to `builds`,
    // in no particular order and maybe more than once.
    int64_t inside(const WakeChain& chain, const ChainSegment& segment, std::vector<uint32_t>& builds) const;

private:
    struct Entry
    {
        uint32_t build = 0;             // in Pipelines::builds
        int64_t reached = 0;            // the latest end of this entry and the previous ones, since calls can be nested
    };
    const Trace& trace_;
    std::vector<std::vector<Entry>> threads_;       // by thread, sorted by t0
};

struct PipelineTotals
{
    size_t count = 0, cached = 0;       // cached: the ones known to come entirely from the cache
    int64_t time = 0, longest = 0;      // time: the sum, even if several threads worked at once
    size_t inSlowFrames = 0;            // the ones that held up a slow frame
};
PipelineTotals pipelineTotals(const Trace& trace, const SequenceBlame& blame);

// "The game created 240 pipelines of Direct3D 12, which took 1.20 s added up. The longest took 85.0 ms. ..."
std::string pipelinesText(const Trace& trace, const PipelineTotals& totals);
// What was recorded but could not be used, from any program; empty if there is nothing.
std::string missingPipelinesText(const Trace& trace);
// "Direct3D 12 was creating 3 pipelines during 21.4 ms of the extra 22.0 ms."
std::string creatingText(const Trace& trace, size_t builds, bool cached, int64_t inside, int64_t excess);
std::string_view pipelineCallText(PipelineCall call);           // "Creating a pipeline"
std::string cacheText(const PipelineBuild& build);              // "Its shaders were already compiled."
}

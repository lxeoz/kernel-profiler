#pragma once
#include "model/pipelines.h"
#include "trace/kernel_events.h"

#include <evntcons.h>
#include <optional>
#include <unordered_map>

namespace kprof
{
struct CacheLookups { uint32_t lookups, hits; };
std::optional<CacheLookups> decodeCacheLookups(Payload data);

// Joins the start of each call that creates a pipeline with its end. Those events carry no data, not even which pipeline: they
// are joined by thread, because the call does not return until it is done.
class PipelineEvents
{
public:
    void onEvent(const EVENT_RECORD& record);

    // begin: where a circular capture starts to be complete, 0 if it is not circular. A call under way at either edge is included,
    // cut at that edge, unless events were lost: then its start and its end may not belong together. `process` and `thread` hold
    // the PID and the TID.
    Pipelines take(int64_t begin, int64_t end, bool eventsLost);

private:
    struct Thread
    {
        std::vector<PipelineBuild> open;    // nested calls, at most one of each kind
        int64_t last = 0;                   // when a call last started or ended
    };
    // An end without a start.
    struct Orphan
    {
        PipelineBuild build;
        int64_t before = 0;                 // Thread::last until then
    };
    void onStart(Thread& thread, const PipelineBuild& build);
    void onEnd(Thread& thread, const PipelineBuild& build);

    std::unordered_map<uint64_t, Thread> threads_;      // by PID and TID
    std::vector<Orphan> orphans_;
    Pipelines pipelines_;
};
}

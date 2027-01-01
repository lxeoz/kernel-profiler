#include "trace/pipeline_events.h"
#include "base/event_sources.h"
#include "trace/payload_reader.h"

#include <algorithm>
#include <utility>

namespace kprof
{
namespace
{
constexpr USHORT kFirstCall = 155, kLastCall = 160, kLastCache = 163;       // a start and an end per kind of call, then a cache event per kind
constexpr USHORT kFirstTask = 66;                                           // one task per kind
constexpr UCHAR kInfo = 0, kStart = 1, kStop = 2;
}

std::optional<CacheLookups> decodeCacheLookups(Payload data)
{
    Reader in(data);
    const uint32_t lookups = in.get<uint32_t>();
    const uint64_t shipped = in.get<uint32_t>(), kept = in.get<uint32_t>();     // compiled by the developer, or on this PC earlier
    const uint64_t ignored = in.get<uint32_t>();                                // found, but the driver rejected it
    in.skip(4 * 4);                                                             // optional variants, and what was stored
    if (!in.ok()) return std::nullopt;
    const uint64_t found = shipped + kept;
    return CacheLookups{ lookups, (uint32_t)std::min<uint64_t>(lookups, found > ignored ? found - ignored : 0) };
}

void PipelineEvents::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const EVENT_DESCRIPTOR& event = header.EventDescriptor;
    if (header.ProviderId != source::Direct3D12 || event.Id < kFirstCall || event.Id > kLastCache) return;
    const bool cache = event.Id > kLastCall;
    const USHORT kind = cache ? event.Id - kLastCall - 1 : (event.Id - kFirstCall) / 2;
    const UCHAR opcode = cache ? kInfo : (event.Id - kFirstCall) % 2 ? kStop : kStart;
    // Some versions of Direct3D use the ids of the cache events for something else.
    if (cache && event.Task != kFirstTask + kind) return;
    if (event.Version != 0 || event.Task != kFirstTask + kind || event.Opcode != opcode)
    {
        ++pipelines_.unknown;
        return;
    }

    Thread& thread = threads_[(uint64_t)header.ProcessId << 32 | header.ThreadId];
    PipelineBuild build{ .t0 = header.TimeStamp.QuadPart, .t1 = header.TimeStamp.QuadPart, .process = header.ProcessId, .thread = header.ThreadId, .call = (PipelineCall)kind };
    if (opcode == kStart) onStart(thread, build);
    else if (opcode == kStop) onEnd(thread, build);
    // A cache event comes just before the end of its call. When the call fails it can come just after, and then it is ignored.
    else if (!thread.open.empty() && thread.open.back().call == build.call)
        if (const auto found = decodeCacheLookups({ static_cast<const uint8_t*>(record.UserData), record.UserDataLength }))
            thread.open.back().lookups = found->lookups, thread.open.back().hits = found->hits;
}

void PipelineEvents::onStart(Thread& thread, const PipelineBuild& build)
{
    // A call never makes another of its own kind: the end of the earlier one was lost, and so were those of the calls inside it.
    const auto same = std::ranges::find(thread.open, build.call, &PipelineBuild::call);
    pipelines_.unpaired += (uint32_t)(thread.open.end() - same);
    thread.open.erase(same, thread.open.end());
    thread.open.push_back(build);
    thread.last = build.t0;
}

void PipelineEvents::onEnd(Thread& thread, const PipelineBuild& build)
{
    const int64_t before = std::exchange(thread.last, build.t1);
    const auto start = std::ranges::find(thread.open, build.call, &PipelineBuild::call);
    if (start == thread.open.end())
    {
        orphans_.push_back({ build, before });
        return;
    }
    PipelineBuild done = *start;
    done.t1 = build.t1;
    pipelines_.unpaired += (uint32_t)(thread.open.end() - start) - 1;
    thread.open.erase(start, thread.open.end());
    if (done.t1 >= done.t0) pipelines_.builds.push_back(done);
    else ++pipelines_.unpaired;
}

Pipelines PipelineEvents::take(int64_t begin, int64_t end, bool eventsLost)
{
    std::vector<PipelineBuild>& builds = pipelines_.builds;
    for (Orphan& orphan : orphans_)
    {
        // Its start can only be explained by what was overwritten. In a capture that is complete from its beginning it is unknown.
        if (begin && !eventsLost && orphan.before < begin)
        {
            orphan.build.t0 = std::min(begin, orphan.build.t1);
            builds.push_back(orphan.build);
        }
        else if (orphan.build.t1 > begin) ++pipelines_.unpaired;
    }
    for (auto& [id, thread] : threads_)
        for (PipelineBuild& build : thread.open)
        {
            // If it started before `begin`, its end may have been overwritten.
            if (!eventsLost && build.t0 >= begin && build.t0 < end)
            {
                build.t1 = end;
                builds.push_back(build);
            }
            else ++pipelines_.unpaired;
        }
    threads_.clear();
    orphans_.clear();
    std::erase_if(builds, [&](const PipelineBuild& build) { return build.t1 <= begin; });
    for (PipelineBuild& build : builds) build.t0 = std::max(build.t0, begin);
    std::ranges::stable_sort(builds, {}, [](const PipelineBuild& build) { return std::pair(build.t0, build.thread); });
    return std::exchange(pipelines_, {});
}
}

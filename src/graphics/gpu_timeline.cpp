#include "graphics/gpu_timeline.h"

#include <algorithm>
#include <set>

namespace kprof
{
namespace
{
constexpr size_t kMaxInFlight = 4096;           // per queue. More means that the ends are being lost
constexpr size_t kMaxPackets = 32'000'000;      // about 1 GB, which is hours of play. The rest is ignored
constexpr size_t kMatchSample = 2000;           // how many packets or runs are enough to compare a queue with a context
constexpr double kMinMatch = 0.8;               // share of the packets that must end with the context

using Span = GpuTimeline::Span;

// Returns the parts of [t0, t1] in which the engine was free, and marks them as busy. busy: without overlaps and by time.
// None of it ends after t1, because packets come in the order in which they end.
std::vector<Span> takeFree(std::vector<Span>& busy, int64_t t0, int64_t t1)
{
    std::vector<Span> free;
    if (t1 <= t0) return free;
    int64_t end = t1, start = t0;
    for (; !busy.empty() && busy.back().t1 > t0; busy.pop_back())
    {
        if (busy.back().t1 < end) free.push_back({ busy.back().t1, end });
        end = busy.back().t0;
        start = std::min(start, end);
    }
    if (end > t0) free.push_back({ t0, end });
    busy.push_back({ start, t1 });
    return free;
}
}

// ---- Events ----------------------------------------------------------------

GpuTimeline::Queue& GpuTimeline::queueOf(uint64_t handle)
{
    auto [it, isNew] = handles_.try_emplace(handle, uint32_t(queues_.size()));
    if (isNew) queues_.emplace_back();
    return queues_[it->second];
}

void GpuTimeline::onContext(uint64_t context, uint64_t device, uint32_t node, uint32_t pid)
{
    // The list of what was already open comes when there may be packets running, so the queue may exist. Complete it.
    Queue& queue = queueOf(context);
    if (auto adapter = devices_.find(device); adapter != devices_.end()) queue.engine = EngineId{ adapter->second, node };
    if (pid != kUnknownPid) queue.pid = pid;
}

void GpuTimeline::onHwQueue(uint64_t context, uint64_t gpuHandle, uint64_t handle)
{
    std::optional<EngineId> engine;
    uint32_t pid = kUnknownPid;
    if (auto parent = handles_.find(context); parent != handles_.end())
    {
        engine = queues_[parent->second].engine;
        pid = queues_[parent->second].pid;
    }
    Queue& queue = queueOf(handle);
    queue.hardware = true;
    queue.gpuContext = context;
    queue.gpuHandle = gpuHandle;
    if (engine) queue.engine = engine;
    if (pid != kUnknownPid) queue.pid = pid;
}

void GpuTimeline::onQueued(uint64_t handle, uint32_t sequence, uint64_t fence, uint32_t pid, int64_t time)
{
    if (!firstTime_) firstTime_ = time;
    Queue& queue = queueOf(handle);
    // For a context that existed before the capture, the process that queues the packet is its owner.
    if (queue.pid == kUnknownPid) queue.pid = pid;
    if (queue.waiting.size() >= kMaxInFlight) queue.waiting.pop_front();
    queue.waiting.push_back({ .fence = fence, .sequence = sequence, .queued = time });
}

template <class Key>
void GpuTimeline::submit(uint64_t handle, Packet packet, Key Packet::* key)
{
    if (!firstTime_) firstTime_ = packet.submitted;
    Queue& queue = queueOf(handle);
    // The ones before this will never be submitted. They were waits, or were canceled.
    auto it = std::ranges::find(queue.waiting, packet.*key, key);
    if (it != queue.waiting.end())
    {
        packet.queued = it->queued;
        queue.waiting.erase(queue.waiting.begin(), it + 1);
    }
    if (packet.queued < queue.memoryReady) packet.memoryWait = queue.memoryWait;
    if (queue.running.size() >= kMaxInFlight) queue.running.pop_front();
    queue.running.push_back(packet);
}

template <class Key>
void GpuTimeline::finish(uint64_t handle, Key id, Key Packet::* key, int64_t time)
{
    auto known = handles_.find(handle);
    if (known == handles_.end()) return;
    Queue& queue = queues_[known->second];
    // A queue runs in order, so if earlier packets remain, the event of their end was lost.
    auto it = std::ranges::find(queue.running, id, key);
    if (it == queue.running.end()) return;
    Packet packet = *it;
    packet.done = time;
    queue.running.erase(queue.running.begin(), it + 1);
    if (packetCount_ >= kMaxPackets || time < packet.submitted) return;
    queue.done.push_back(packet);
    ++packetCount_;
}

int64_t GpuTimeline::idleSince(uint64_t handle) const
{
    const auto known = handles_.find(handle);
    if (known == handles_.end()) return 0;
    const Queue& queue = queues_[known->second];
    return !queue.running.empty() ? INT64_MAX : queue.done.empty() ? 0 : queue.done.back().done;
}

void GpuTimeline::onMemoryReady(uint64_t handle, uint32_t wait, int64_t time)
{
    Queue& queue = queueOf(handle);
    queue.memoryWait = wait;
    queue.memoryReady = time;
}

void GpuTimeline::onDmaStart(uint64_t context, uint32_t sequence, int64_t time)
{
    submit(context, { .sequence = sequence, .queued = time, .submitted = time }, &Packet::sequence);
}

void GpuTimeline::onDmaEnd(uint64_t context, uint32_t sequence, int64_t time)
{
    finish(context, sequence, &Packet::sequence, time);
}

void GpuTimeline::onHwSubmit(uint64_t queue, uint64_t fence, int64_t time)
{
    submit(queue, { .fence = fence, .queued = time, .submitted = time }, &Packet::fence);
    queueOf(queue).hardware = true;
}

void GpuTimeline::onHwDone(uint64_t queue, uint64_t fence, int64_t time)
{
    finish(queue, fence, &Packet::fence, time);
}

// ---- Result ----------------------------------------------------------------

std::vector<GpuTimeline::Group> GpuTimeline::hardwareGroups() const
{
    std::vector<Group> groups;
    std::map<uint64_t, size_t> byContext;
    for (uint32_t q = 0; q < queues_.size(); ++q)
    {
        const Queue& queue = queues_[q];
        if (!queue.hardware) continue;
        size_t at = groups.size();
        if (queue.gpuContext) at = byContext.try_emplace(queue.gpuContext, at).first->second;
        if (at == groups.size()) groups.push_back({ {}, q });
        groups[at].queues.push_back(q);
        if (queue.done.size() > queues_[groups[at].main].done.size()) groups[at].main = q;
    }
    return groups;
}

// The context keeps the engine at least until the packet ends, and the notice arrives a little later.
bool GpuTimeline::endsWith(const Packet& packet, const std::vector<SchedulingLog::Run>& runs) const
{
    auto run = std::ranges::upper_bound(runs, packet.done, {}, &SchedulingLog::Run::t0);
    if (run == runs.begin()) return false;
    --run;
    return run->t1 > packet.submitted - tolerance_ && run->t1 >= packet.done - notice_;
}

GpuTimeline::Owners GpuTimeline::matchLog(const std::map<EngineId, SchedulingLog::EngineRuns>& log)
{
    using Run = SchedulingLog::Run;
    Owners owners;
    const std::vector<Group> groups = hardwareGroups();
    for (const auto& [id, engine] : log)
    {
        std::map<uint64_t, std::vector<Run>> runsOf;
        for (const Run& run : engine.runs)
            if (run.t0 >= firstTime_) runsOf[run.context].push_back(run);

        struct Match { double score; uint64_t context; size_t group; uint32_t main; };
        std::vector<Match> matches;
        for (size_t g = 0; g < groups.size(); ++g)
        {
            const Queue& busiest = queues_[groups[g].main];
            if (busiest.engine && busiest.engine != id) continue;
            const std::vector<Span> spans = spansOf(groups[g], nullptr);
            for (const auto& [context, runs] : runsOf)
            {
                if (context && (context == busiest.gpuHandle || context == busiest.gpuContext)) { matches.push_back({ 2, context, g, groups[g].main }); continue; }

                // The log may use other identifiers. Then a context is recognized because the packets of the group end while it
                // has the engine. Packets of a program that waits for a game that fills the GPU may seem to do so too, but
                // little of what the game runs is inside them, so that is measured as well. It only adds to the score and is
                // not required, because a context alone in the GPU keeps the engine between its packets.
                // insideOf: share of the runs of the context that are inside the packets.
                auto insideOf = [&](const std::vector<Span>& these) {
                    size_t inside = 0, sampled = 0, step = runs.size() / kMatchSample + 1;
                    for (size_t i = 0; i < runs.size(); i += step, ++sampled)
                    {
                        auto span = std::ranges::lower_bound(these, runs[i].t1 - tolerance_, {}, &Span::t1);
                        inside += span != these.end() && span->t0 - tolerance_ <= runs[i].t0;
                    }
                    return double(inside) / double(sampled);
                };
                // One matching queue is enough, because the others may run apart. One of those may end with the context by
                // chance, but few of the runs are inside its packets, so its score is low.
                double packetsEnd = 0, best = 0;
                uint32_t main = 0;
                for (uint32_t q : groups[g].queues)
                {
                    const std::vector<Packet>& done = queues_[q].done;
                    if (done.size() * 4 < busiest.done.size()) continue;
                    size_t first = std::ranges::lower_bound(done, engine.t0, {}, &Packet::submitted) - done.begin();
                    size_t last = std::ranges::upper_bound(done, engine.t1, {}, &Packet::done) - done.begin();
                    if (first >= last) continue;
                    size_t ended = 0, sampled = 0, step = (last - first) / kMatchSample + 1;
                    for (size_t i = first; i < last; i += step, ++sampled) ended += endsWith(done[i], runs);
                    const double part = double(ended) / double(sampled);
                    if (part < kMinMatch) continue;
                    if (const double score = part * (1 + insideOf(spansOf({ { q }, q }, nullptr))); score > best) best = score, packetsEnd = part, main = q;
                }
                if (packetsEnd < kMinMatch) continue;

                matches.push_back({ packetsEnd * (1 + insideOf(spans)) / 2, context, g, main });
            }
        }

        // From best to worst, pair each context with one group and each group with one context.
        std::ranges::stable_sort(matches, std::greater{}, &Match::score);
        std::set<size_t> usedGroups;
        for (const Match& match : matches)
        {
            if (usedGroups.contains(match.group) || owners.contains({ id, match.context })) continue;
            usedGroups.insert(match.group);
            Group& group = owners[{ id, match.context }] = groups[match.group];
            group.main = match.main;
            for (uint32_t q : group.queues) if (!queues_[q].engine) queues_[q].engine = id;
            findApart(group, engine, runsOf[match.context], &queues_[group.main].done);
        }

        // The groups without a context may have run in one that no group matched, or apart from the log.
        std::vector<Run> unclaimed;
        for (const Run& run : engine.runs) if (!owners.contains({ id, run.context })) unclaimed.push_back(run);
        for (size_t g = 0; g < groups.size(); ++g)
            if (!usedGroups.contains(g) && queues_[groups[g].main].engine == id) findApart(groups[g], engine, unclaimed, nullptr);
    }
    return owners;
}

void GpuTimeline::findApart(const Group& group, const SchedulingLog::EngineRuns& engine, const std::vector<SchedulingLog::Run>& runs, const std::vector<Packet>* main)
{
    // Compute work can run in parallel with drawing, and then the log of the 3D engine does not show it. Most of its packets may
    // end by chance while drawing goes on, so a few that do not are enough proof. A packet is not counted if one of the main
    // queue ended at about the same time without matching either, because then both notices were late.
    constexpr size_t kLeast = 3;
    for (uint32_t q : group.queues)
    {
        if (main == &queues_[q].done) continue;
        size_t elsewhere = 0;
        for (const Packet& packet : queues_[q].done)
        {
            if (packet.submitted < engine.t0 || packet.done > engine.t1 || endsWith(packet, runs)) continue;
            if (main)
            {
                auto near = std::ranges::lower_bound(*main, packet.done - notice_, {}, &Packet::done);
                if (near != main->end() && near->done <= packet.done + notice_) continue;
            }
            if (++elsewhere >= kLeast) break;
        }
        queues_[q].apart = elsewhere >= kLeast;
    }
}

std::vector<GpuTimeline::Span> GpuTimeline::spansOf(const Group& group, std::vector<int64_t>* ends) const
{
    std::vector<Span> all, spans;
    for (uint32_t q : group.queues)
        if (!queues_[q].apart) for (const Packet& packet : queues_[q].done) all.push_back({ packet.submitted, packet.done });
    std::ranges::sort(all, {}, &Span::t0);
    for (const Span& span : all)
        if (!spans.empty() && span.t0 <= spans.back().t1) spans.back().t1 = std::max(spans.back().t1, span.t1);
        else spans.push_back(span);
    if (ends)
    {
        for (const Span& span : all) ends->push_back(span.t1);
        std::ranges::sort(*ends);
    }
    return spans;
}

uint32_t GpuTimeline::engineIndex(Graphics& graphics, const std::optional<EngineId>& engine)
{
    if (engine)
        if (auto it = engineIndices_.find(*engine); it != engineIndices_.end()) return it->second;

    uint32_t index = uint32_t(graphics.engines.size());
    // Each queue of an unknown engine gets an engine of its own. Together, one engine would seem to run two things at once.
    if (!engine) { graphics.engines.emplace_back(); return index; }
    auto name = nodeNames_.find(*engine);
    graphics.engines.push_back({ engine->first, engine->second, name != nodeNames_.end() ? name->second : std::string() });
    engineIndices_[*engine] = index;
    return index;
}

// A second engine for the queues that run apart. Only the 3D engine is known to have them, for compute work.
uint32_t GpuTimeline::apartIndex(Graphics& graphics, EngineId engine)
{
    const auto [it, isNew] = apartIndices_.try_emplace(engine, uint32_t(graphics.engines.size()));
    if (isNew)
    {
        auto name = nodeNames_.find(engine);
        const std::string known = name != nodeNames_.end() ? name->second : std::string();
        graphics.engines.push_back({ engine.first, engine.second, known == "3D" ? "Compute (3D)" : known });
    }
    return it->second;
}

void GpuTimeline::addMeasured(Graphics& graphics, EngineId id, const SchedulingLog::EngineRuns& log, const Owners& owners)
{
    struct Work
    {
        const Group* group = nullptr;
        std::vector<Span> spans;
        std::vector<int64_t> ends;                  // of its packets
        std::vector<const Packet*> packets;         // by when they ended
    };
    std::map<uint64_t, Work> works;
    for (auto it = owners.lower_bound({ id, 0 }); it != owners.end() && it->first.first == id; ++it)
    {
        Work& work = works[it->first.second];
        work.group = &it->second;
        work.spans = spansOf(it->second, &work.ends);
        for (uint32_t q : it->second.queues)
            if (!queues_[q].apart) for (Packet& packet : queues_[q].done) packet.measured = packet.done > log.t0 && packet.submitted < log.t1 && packet.done <= log.t1 + notice_, work.packets.push_back(&packet);
        std::ranges::sort(work.packets, {}, [](const Packet* p) { return std::pair(p->done, p->submitted); });
    }

    const uint32_t engine = engineIndex(graphics, id);
    std::map<uint64_t, std::vector<SchedulingLog::Run>> runsOf;
    for (const auto& run : log.runs) if (works.contains(run.context)) runsOf[run.context].push_back(run);
    for (const auto& [context, work] : works)
    {
        // Sometimes the log stops halfway through a packet. Count the rest of the packet, which is the most it can have worked.
        const std::vector<SchedulingLog::Run>& runs = runsOf[context];
        int64_t told = 0;
        for (const Packet* packet : work.packets)
        {
            if (!packet->measured || packet->submitted < log.t0 || packet->done > log.t1 || endsWith(*packet, runs)) continue;
            auto run = std::ranges::upper_bound(runs, packet->done, {}, &SchedulingLog::Run::t0);
            const int64_t t0 = std::max({ told, packet->submitted, run != runs.begin() ? std::prev(run)->t1 : 0 });
            told = std::max(told, packet->done);
            if (t0 < packet->done) graphics.packets.push_back({ packet->queued, t0, packet->done, queues_[work.group->main].pid, engine, packet->memoryWait, true });
        }
    }

    for (const auto& run : log.runs)
    {
        // The log also has entries from before the capture, when nothing else is known.
        if (run.t0 < firstTime_ || run.t1 <= run.t0) continue;
        const auto owner = works.find(run.context);
        if (owner == works.end()) { graphics.packets.push_back({ 0, run.t0, run.t1, kUnknownPid, engine, MemoryWait::kNone, false }); continue; }

        // The context worked only while it had something submitted. The rest of the time it kept the engine because no other needed it.
        const Work& work = owner->second;
        auto span = std::ranges::upper_bound(work.spans, run.t0, {}, &Span::t1);
        for (; span != work.spans.end() && span->t0 < run.t1; ++span)
        {
            const bool cutStart = span->t0 > run.t0 + near_, cutEnd = span->t1 < run.t1;
            int64_t t0 = cutStart ? span->t0 : std::max(run.t0, span->t0 - near_);
            const int64_t t1 = cutEnd ? span->t1 : run.t1;
            // Split at the end of each packet, because something may have waited for that one only.
            for (auto end = std::ranges::upper_bound(work.ends, t0 + near_);; ++end)
            {
                const bool last = end == work.ends.end() || *end >= t1 - near_;
                if (!last && *end <= t0 + near_) continue;
                const int64_t until = last ? t1 : *end;
                if (until > t0)
                {
                    auto source = std::ranges::lower_bound(work.packets, until - tolerance_, {}, &Packet::done);
                    const bool known = source != work.packets.end();
                    graphics.packets.push_back({ known ? std::min((*source)->queued, t0) : 0, t0, until, queues_[work.group->main].pid, engine, known ? (*source)->memoryWait : MemoryWait::kNone, cutStart || cutEnd || !last });
                }
                if (last) break;
                t0 = until;
            }
        }
    }
}

void GpuTimeline::addDeduced(Graphics& graphics, const std::map<EngineId, SchedulingLog::EngineRuns>& log)
{
    struct Pending { Packet packet; uint32_t queue; };
    std::map<uint32_t, std::vector<Pending>> byEngine;
    for (uint32_t q = 0; q < queues_.size(); ++q)
    {
        if (queues_[q].done.empty()) continue;
        const Queue& queue = queues_[q];
        auto& pending = byEngine[queue.apart && queue.engine ? apartIndex(graphics, *queue.engine) : engineIndex(graphics, queue.engine)];
        for (const Packet& packet : queues_[q].done) pending.push_back({ packet, q });
    }

    for (auto& [engine, pending] : byEngine)
    {
        std::ranges::sort(pending, {}, [](const Pending& p) { return std::pair(p.packet.done, p.packet.submitted); });
        const GpuEngine& info = graphics.engines[engine];
        auto measured = info.adapter && !queues_[pending.front().queue].apart ? log.find({ info.adapter, info.node }) : log.end();

        // The engine runs one packet at a time, but not always in order of arrival. The desktop can interrupt a game that fills
        // the graphics card, and the packet of the game continues afterwards.
        // With hardware queues and no log, it is unknown which program waited and which one ran, so each gets the most it can
        // have run, and the packets of two programs may overlap.
        std::map<uint32_t, std::vector<Span>> busyOf;
        std::unordered_map<uint32_t, int64_t> queueEnd;     // a queue does run in order
        int64_t measuredEnd = 0;
        for (auto& [packet, q] : pending)
        {
            const Queue& queue = queues_[q];
            int64_t& previous = queueEnd[q];
            int64_t t0 = std::max({ packet.submitted, previous, measuredEnd }), t1 = packet.done;
            previous = std::max(previous, packet.done);
            if (packet.measured) { measuredEnd = std::max(measuredEnd, packet.done); continue; }
            if (measured != log.end())
            {
                // Nothing is deduced inside the stretch that the log covers. What is not in the log did not run.
                if (packet.submitted >= measured->second.t0) t0 = std::max(t0, measured->second.t1);
                else t1 = std::min(t1, measured->second.t0);
            }
            const std::vector<Span> parts = takeFree(busyOf[queue.hardware && measured == log.end() ? queue.pid : kUnknownPid], t0, t1);
            for (const Span& part : parts) graphics.packets.push_back({ packet.queued, part.t0, part.t1, queue.pid, engine, packet.memoryWait, queue.hardware || parts.size() > 1 });
        }
    }
}

void GpuTimeline::build(Graphics& graphics)
{
    auto log = log_.build();
    Owners owners = matchLog(log);

    // Do not trust a log that matches no queue. Its format may have changed.
    std::erase_if(log, [&](const auto& entry)
    {
        auto it = owners.lower_bound({ entry.first, 0 });
        return it == owners.end() || it->first.first != entry.first;
    });

    for (const auto& [id, engine] : log) addMeasured(graphics, id, engine, owners);
    addDeduced(graphics, log);
    std::ranges::sort(graphics.packets, {}, [](const GpuPacket& p) { return std::pair(p.t0, p.t1); });
}
}

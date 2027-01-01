#include "graphics/memory_waits.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr size_t kMaxAsked = 256, kMaxWaiting = 64;     // per fence, and per object or queue. More means that the ends are being lost

template <class T> void push(std::deque<T>& list, const T& value, size_t most)
{
    if (list.size() >= most) list.pop_front();
    list.push_back(value);
}
}

void MemoryWaits::onRequest(uint32_t tid, uint64_t fence) { requests_[tid] = { .fence = fence }; }

void MemoryWaits::onGrowth(uint32_t tid, uint64_t bytes)
{
    if (const auto request = requests_.find(tid); request != requests_.end()) request->second.bytes += bytes;
}

void MemoryWaits::onAnswer(uint32_t tid, bool pending, uint64_t value, int64_t time)
{
    const auto request = requests_.find(tid);
    if (request == requests_.end()) return;
    if (pending && request->second.fence) push(fences_[request->second.fence], { .value = value, .bytes = request->second.bytes, .time = time }, kMaxAsked);
    requests_.erase(request);
}

void MemoryWaits::onThreadWaits(uint32_t pid, uint32_t tid, uint64_t object, uint64_t value, int64_t time)
{
    push(threads_[object], { .pid = pid, .tid = tid, .value = value, .time = time }, kMaxWaiting);
}

void MemoryWaits::onReached(uint64_t object, uint64_t fence, uint64_t value, int64_t time)
{
    const auto waiting = threads_.find(object);
    if (waiting == threads_.end()) return;
    for (const Waiting& wait : waiting->second)
        if (wait.value == value) add(wait, fence, wait.time, time);
    std::erase_if(waiting->second, [&](const Waiting& wait) { return wait.value <= value; });
}

void MemoryWaits::onQueueWaits(uint32_t pid, uint64_t queue, uint32_t sequence, uint64_t fence, uint64_t value, int64_t time)
{
    if (fences_.contains(fence)) push(queues_[queue], { .pid = pid, .tid = MemoryWait::kNone, .sequence = sequence, .fence = fence, .value = value, .time = time }, kMaxWaiting);
}

std::optional<uint32_t> MemoryWaits::onQueueGoesOn(uint64_t queue, uint32_t sequence, int64_t idleSince, int64_t time)
{
    const auto waiting = queues_.find(queue);
    if (waiting == queues_.end()) return {};
    const auto wait = std::ranges::find(waiting->second, sequence, &Waiting::sequence);
    if (wait == waiting->second.end()) return {};
    const Waiting found = *wait;
    waiting->second.erase(waiting->second.begin(), wait + 1);       // a queue runs in order, so the earlier ones are over too
    return add(found, found.fence, std::max(found.time, idleSince), time);
}

std::optional<uint32_t> MemoryWaits::add(const Waiting& from, uint64_t fence, int64_t t0, int64_t t1)
{
    const auto asked = fences_.find(fence);
    if (asked == fences_.end() || !std::ranges::contains(asked->second, from.value, &Asked::value)) return {};
    uint64_t bytes = 0;
    for (Asked& request : asked->second)
    {
        if (request.value > from.value) continue;
        if (!request.ready) request.ready = t1;
        // A request that nobody waited for may have been ready for a long time.
        if (request.ready > t0 && request.time >= from.time - recent_) bytes += request.bytes;
    }
    if (t1 <= t0 || t1 < last_) return {};
    last_ = t1;
    waits_.push_back({ .t0 = t0, .t1 = t1, .process = from.pid, .thread = from.tid, .bytes = bytes });
    return (uint32_t)waits_.size() - 1;
}
}

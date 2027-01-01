#pragma once
#include "model/graphics.h"

#include <deque>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kprof
{
// Finds the waits for video memory. When a program asks Windows to make memory ready in the graphics card, Windows answers at
// once with the value that a fence will reach when it is. Then something waits for that fence and value: a thread, as in
// Direct3D 12 when it creates a resource, or a queue of the graphics card, as in Direct3D 11.
// A wait counts only if both its start and its end name the fence. Nothing is deduced from events that merely coincide in time.
class MemoryWaits
{
public:
    explicit MemoryWaits(int64_t qpcFrequency) : recent_(qpcFrequency / 50) {}

    // The steps of a request, all on the thread that makes it.
    void onRequest(uint32_t tid, uint64_t fence);
    void onGrowth(uint32_t tid, uint64_t bytes);        // the process now has this much more video memory
    void onAnswer(uint32_t tid, bool pending, uint64_t value, int64_t time);

    // A thread knows the fence as `object`, and only the end of the wait gives both identifiers.
    void onThreadWaits(uint32_t pid, uint32_t tid, uint64_t object, uint64_t value, int64_t time);
    void onReached(uint64_t object, uint64_t fence, uint64_t value, int64_t time);

    void onQueueWaits(uint32_t pid, uint64_t queue, uint32_t sequence, uint64_t fence, uint64_t value, int64_t time);
    // idleSince: the queue was busy until then, so it was not waiting. Returns the index of the wait in take(), if it was for memory.
    std::optional<uint32_t> onQueueGoesOn(uint64_t queue, uint32_t sequence, int64_t idleSince, int64_t time);

    std::vector<MemoryWait> take() { return std::move(waits_); }        // by t1

private:
    struct Request { uint64_t fence = 0, bytes = 0; };
    struct Asked { uint64_t value = 0, bytes = 0; int64_t time = 0, ready = 0; };     // ready: end of the first wait that proves it was ready; 0 = none yet
    struct Waiting
    {
        uint32_t pid = 0, tid = 0, sequence = 0;
        uint64_t fence = 0, value = 0;
        int64_t time = 0;
    };
    std::optional<uint32_t> add(const Waiting& from, uint64_t fence, int64_t t0, int64_t t1);

    std::unordered_map<uint32_t, Request> requests_;                // in progress, by thread
    std::unordered_map<uint64_t, std::deque<Asked>> fences_;        // requests answered as pending, by fence
    std::unordered_map<uint64_t, std::deque<Waiting>> threads_;     // waiting threads, by object
    std::unordered_map<uint64_t, std::deque<Waiting>> queues_;      // waits of each queue
    int64_t recent_;                        // 20 ms: an older request is not added to the bytes of a wait
    int64_t last_ = 0;                      // end of the last wait
    std::vector<MemoryWait> waits_;
};
}

#pragma once
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace kprof
{
enum class StackOwner : uint8_t { Sample, Run, Wake, MemoryRequest };

// Joins each stack with the event that requested it. Stacks arrive in separate events that say the
// time and the thread of the event they belong to, in two parts:
//   - the kernel part, right away, one per event. Several events of a thread may share a
//     timestamp; their stacks arrive in the same order as the events.
//   - the user part, when the thread returns to user mode. Windows delivers only one per stay in
//     the kernel, with the time of the first event. Later events belong to the same call and share
//     it; earlier ones will never get any.
class StackMatcher
{
public:
    struct Entry
    {
        int64_t time = 0;
        uint32_t index = 0;             // sample, run, wake or request, depending on owner
        StackOwner owner = StackOwner::Sample;
        // The event comes from a DPC: the user part would be that of the interrupted thread.
        bool kernelOnly = false;
        int32_t kernelStack = -1;       // set by the caller of kernelPart()
    };

    // The events of a thread arrive in time order.
    void expect(uint32_t tid, uint32_t cpu, const Entry& entry);

    // Event that owns the kernel part, or nullptr. Valid until the next call.
    Entry* kernelPart(uint32_t tid, uint32_t cpu, int64_t time);
    // The thread has no user part: stop waiting for anything else for that event.
    void settle(uint32_t tid, uint32_t cpu, const Entry* entry);

    // Events that share the user part with that time. Everything pending for the thread is
    // forgotten. The result is valid until the next call.
    std::span<const Entry> userPart(uint32_t tid, uint32_t cpu, int64_t time);

    size_t pending() const;

private:
    // Per thread. Some threads never return to user mode and some events get no stack: without a
    // limit, the list would grow with the length of the capture.
    static constexpr size_t kMaxPending = 4096;

    // Idle threads share TID 0: their CPU tells them apart.
    static uint64_t keyOf(uint32_t tid, uint32_t cpu) { return tid ? tid : (1ull << 32) | cpu; }

    std::unordered_map<uint64_t, std::vector<Entry>> pending_;
    std::vector<Entry> delivered_;
};
}

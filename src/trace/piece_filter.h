#pragma once
#include "model/trace.h"
#include "trace/private_text.h"
#include "trace/raw_events.h"

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Decides which events of a capture go to a piece of it, and covers the private data in them. Used by etl_piece.
namespace kprof
{
// What the events of the stretch mention. The lists of modules, files and .NET functions of a capture are those of the whole PC:
// only what is mentioned is kept. First pass it all the events, then call finish(), then query.
class Mentions
{
public:
    Mentions(const Piece& piece, std::span<const uint32_t> programs);

    void onEvent(const RawEvent& event);
    void finish();

    bool program(uint32_t pid) const { return programs_.contains(pid); }
    bool thread(uint32_t tid) const { return threads_.contains(tid); }      // of one of the programs
    bool call(uint64_t irp) const { return irps_.contains(irp); }           // a file system call of one of those threads
    // Whether at that time there was a sample, or one of those threads was woken.
    bool moment(int64_t time) const { return moments_.contains(time); }
    bool file(uint64_t key) const { return key && files_.contains(key); }
    bool code(uint32_t pid, uint64_t from, uint64_t size) const;            // some address in that range

private:
    struct Call { uint32_t tid; uint64_t irp, key; };

    int64_t t0_, t1_;
    std::unordered_set<uint32_t> programs_, threads_;
    std::vector<uint64_t> room_;                                // for decodeStack
    std::vector<Call> calls_;
    std::vector<std::pair<uint32_t, int64_t>> wakes_;           // thread and time
    std::unordered_set<int64_t> moments_;
    std::unordered_set<uint64_t> files_, irps_;
    // Addresses in stacks, by process, and those of samples, which only say their thread. Sorted vectors after finish().
    std::unordered_map<uint32_t, std::unordered_set<uint64_t>> stackAddresses_;
    std::unordered_set<uint64_t> sampleAddresses_;
    std::unordered_map<uint32_t, std::vector<uint64_t>> sortedStackAddresses_;
    std::vector<uint64_t> sortedSampleAddresses_;
};

class Copier
{
public:
    Copier(const Piece& piece, const PrivateText& texts, const Mentions& mentions, int64_t frequency);

    // The bytes to write for an event, valid until the next call. Empty = it is left out.
    std::span<const uint8_t> take(const RawEvent& event) { return event.kernel ? takeKernel(event) : takeOther(event); }
    uint64_t unreadable() const { return unreadable_; }         // events left out because they were not as expected

private:
    // When an event has to have happened to be copied.
    enum class When : uint8_t
    {
        Stretch,        // in the stretch
        Lead,           // in the stretch or a little before
        Log,            // in the stretch or quite a bit before or after
        Always
    };
    struct Wanted;
    static const Wanted kWanted[];

    bool in(int64_t time, When when) const;
    std::span<const uint8_t> bad();
    std::span<const uint8_t> takeKernel(const RawEvent& event);
    std::span<const uint8_t> takeOther(const RawEvent& event);

    // These change something in the event.
    std::span<const uint8_t> resized(const RawEvent& event, std::span<const uint8_t> data, size_t zeros = 0);
    template <class Change> std::span<const uint8_t> wideAt(const RawEvent& event, size_t offset, Change change);
    std::span<const uint8_t> process(const RawEvent& event);
    std::span<const uint8_t> image(const RawEvent& event);
    std::span<const uint8_t> environment(const RawEvent& event);
    std::span<const uint8_t> services(const RawEvent& event);
    std::span<const uint8_t> multimedia(const RawEvent& event);
    std::span<const uint8_t> batch(const RawEvent& event);
    std::span<const uint8_t> managed(const RawEvent& event);

    const PrivateText& texts_;
    const Mentions& mentions_;
    int64_t t0_, t1_, lead_, log_;
    uint64_t unreadable_ = 0;
    std::vector<uint8_t> out_;
};
}

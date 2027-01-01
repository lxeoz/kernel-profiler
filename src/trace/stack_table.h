#pragma once
#include "model/trace.h"
#include "trace/image_map.h"

#include <span>
#include <unordered_map>

namespace kprof
{
// Distinct stacks of the trace: each one is stored once and referred to by index.
class StackTable
{
public:
    explicit StackTable(const ImageMap& images) : images_(images) {}

    int32_t intern(uint32_t pid, int64_t time, std::span<const uint64_t> addresses);
    // Stack made of the frames of `top` followed by those of `bottom`.
    int32_t join(int32_t top, int32_t bottom);

    std::vector<std::vector<Frame>> take() { return std::move(stacks_); }

private:
    // A stack that was already resolved. Its addresses are in rawAddresses_.
    struct Raw { uint64_t hash = 0; size_t offset = 0; uint32_t count = 0, pid = 0; int32_t id = -1; };

    Raw& slotOf(uint64_t hash, uint32_t pid, std::span<const uint64_t> addresses);
    void remember(uint64_t hash, uint32_t pid, std::span<const uint64_t> addresses, int32_t id);
    int32_t add(std::vector<Frame> frames);

    const ImageMap& images_;
    std::vector<std::vector<Frame>> stacks_;
    std::unordered_multimap<uint64_t, int32_t> byHash_;
    // Hash table with open addressing; a slot without an id is free. It is searched once or twice per event, and is much
    // faster than std::unordered_map.
    std::vector<Raw> known_ = std::vector<Raw>(1024);
    size_t knownCount_ = 0;
    std::vector<uint64_t> rawAddresses_;
    std::unordered_map<uint64_t, int32_t> joined_;
};
}

#include "trace/stack_table.h"

#include <algorithm>
#include <utility>

namespace kprof
{
namespace
{
uint64_t hashOf(std::span<const uint64_t> values, uint64_t seed)
{
    uint64_t hash = seed ^ values.size();
    for (uint64_t value : values)
    {
        hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
        hash *= 0xBF58476D1CE4E5B9ull;
    }
    return hash;
}
}

int32_t StackTable::intern(uint32_t pid, int64_t time, std::span<const uint64_t> addresses)
{
    // With a stack on every context switch almost all of them repeat, and resolving addresses is the
    // most expensive part of loading: first check whether the same list was already resolved.
    if (std::ranges::all_of(addresses, isKernelAddress)) pid = 0;
    uint64_t hash = hashOf(addresses, pid);
    if (const Raw& known = slotOf(hash, pid, addresses); known.id >= 0) return known.id;

    std::vector<Frame> frames;
    frames.reserve(addresses.size());
    bool reusable = true;
    for (uint64_t address : addresses)
    {
        bool permanent = false;
        frames.push_back(images_.resolve(pid, address, time, &permanent));
        reusable &= permanent;
    }
    int32_t id = add(std::move(frames));
    if (reusable) remember(hash, pid, addresses, id);
    return id;
}

// The slot of that stack, or the free one where it would go.
StackTable::Raw& StackTable::slotOf(uint64_t hash, uint32_t pid, std::span<const uint64_t> addresses)
{
    const size_t mask = known_.size() - 1;
    for (size_t i = (hash ^ hash >> 32) & mask;; i = (i + 1) & mask)
    {
        Raw& raw = known_[i];
        if (raw.id < 0) return raw;
        if (raw.hash == hash && raw.pid == pid && std::ranges::equal(std::span(rawAddresses_).subspan(raw.offset, raw.count), addresses)) return raw;
    }
}

void StackTable::remember(uint64_t hash, uint32_t pid, std::span<const uint64_t> addresses, int32_t id)
{
    if (++knownCount_ * 2 > known_.size())
    {
        const std::vector<Raw> old = std::exchange(known_, std::vector<Raw>(known_.size() * 2));
        for (const Raw& raw : old)
            if (raw.id >= 0) slotOf(raw.hash, raw.pid, std::span(rawAddresses_).subspan(raw.offset, raw.count)) = raw;
    }
    slotOf(hash, pid, addresses) = { hash, rawAddresses_.size(), (uint32_t)addresses.size(), pid, id };
    rawAddresses_.insert(rawAddresses_.end(), addresses.begin(), addresses.end());
}

int32_t StackTable::join(int32_t top, int32_t bottom)
{
    auto [it, added] = joined_.try_emplace(((uint64_t)(uint32_t)top << 32) | (uint32_t)bottom, -1);
    if (added)
    {
        std::vector<Frame> frames = stacks_[top];
        frames.insert(frames.end(), stacks_[bottom].begin(), stacks_[bottom].end());
        it->second = add(std::move(frames));
    }
    return it->second;
}

int32_t StackTable::add(std::vector<Frame> frames)
{
    uint64_t hash = hashOf(frames, 0);
    auto [first, last] = byHash_.equal_range(hash);
    for (auto it = first; it != last; ++it)
        if (stacks_[it->second] == frames) return it->second;
    int32_t id = (int32_t)stacks_.size();
    stacks_.push_back(std::move(frames));
    byHash_.emplace(hash, id);
    return id;
}
}

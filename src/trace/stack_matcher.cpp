#include "trace/stack_matcher.h"

#include <algorithm>

namespace kprof
{
void StackMatcher::expect(uint32_t tid, uint32_t cpu, const Entry& entry)
{
    auto& list = pending_[keyOf(tid, cpu)];
    if (list.size() >= kMaxPending) list.erase(list.begin(), list.begin() + kMaxPending / 2);
    list.push_back(entry);
}

StackMatcher::Entry* StackMatcher::kernelPart(uint32_t tid, uint32_t cpu, int64_t time)
{
    auto it = pending_.find(keyOf(tid, cpu));
    if (it == pending_.end()) return nullptr;
    auto [first, last] = std::ranges::equal_range(it->second, time, {}, &Entry::time);
    if (first == last) return nullptr;
    auto waiting = std::find_if(first, last, [](const Entry& e) { return e.kernelStack < 0; });
    return waiting == last ? &*first : &*waiting;
}

void StackMatcher::settle(uint32_t tid, uint32_t cpu, const Entry* entry)
{
    auto it = pending_.find(keyOf(tid, cpu));
    if (it != pending_.end()) it->second.erase(it->second.begin() + (entry - it->second.data()));
}

std::span<const StackMatcher::Entry> StackMatcher::userPart(uint32_t tid, uint32_t cpu, int64_t time)
{
    delivered_.clear();
    auto it = pending_.find(keyOf(tid, cpu));
    if (it == pending_.end()) return {};
    // An event with no kernel part only gets the user part if that part carries its time. Otherwise
    // no stack was requested for it.
    bool first = true;
    for (const Entry& entry : it->second)
    {
        if (entry.time < time) continue;
        if ((first && entry.time == time) || entry.kernelStack >= 0) delivered_.push_back(entry);
        first = false;
    }
    it->second.clear();
    return delivered_;
}

size_t StackMatcher::pending() const
{
    size_t total = 0;
    for (const auto& [key, list] : pending_) total += list.size();
    return total;
}
}

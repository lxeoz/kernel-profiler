#pragma once
#include "model/frame_namer.h"

#include <stop_token>
#include <string>
#include <unordered_set>
#include <vector>

// Who asks Windows for memory. Only the large blocks that a program gets directly are recorded. Small allocations come
// out of them, so the function shown is the one that needed a new block and not always the one that uses most memory.
namespace kprof
{
struct MemoryCost
{
    uint32_t process = kNoIndex;
    std::string function;                   // the innermost one that is not part of Windows; empty without a stack
    uint32_t requests = 0;
    uint64_t bytes = 0;                     // asked for
    uint64_t kept = 0;                      // of those, not freed by the end of the range
    int32_t stack = -1;                     // the one that asked for most
};

struct MemoryScope
{
    int64_t t0 = INT64_MIN, t1 = INT64_MAX;
    std::vector<uint32_t> processes;        // empty = all
};
// Most kept first, and then most asked for. If a stop is requested it returns early with an empty result.
std::vector<MemoryCost> memoryCosts(const Trace& trace, FrameNamer& namer, const MemoryScope& scope = {}, std::stop_token stop = {});
std::unordered_set<uint32_t> requestModules(const Trace& trace, const MemoryScope& scope = {});    // the ones to symbolize
bool requestsRecorded(const Trace& trace);
}

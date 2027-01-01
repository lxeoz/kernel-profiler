#include "analysis/memory_requests.h"
#include "analysis/formatters.h"

#include <algorithm>
#include <map>
#include <unordered_map>
#include <utility>

namespace kprof
{
namespace
{
constexpr size_t kStopCheckEvery = 4096;        // requests between two looks at the stop token

bool wanted(const MemoryScope& scope, const MemoryRequest& request)
{
    return request.time >= scope.t0 && request.time < scope.t1 && (scope.processes.empty() || std::ranges::contains(scope.processes, request.process));
}
}

bool requestsRecorded(const Trace& trace)
{
    const std::string* asked = trace.setting("capture_allocations");
    return !trace.memoryRequests.empty() || (asked && *asked == "on");
}

std::unordered_set<uint32_t> requestModules(const Trace& trace, const MemoryScope& scope)
{
    std::unordered_set<uint32_t> modules;
    std::unordered_set<int32_t> seen;
    for (const MemoryRequest& request : trace.memoryRequests)
    {
        if (!wanted(scope, request) || request.stack < 0 || (size_t)request.stack >= trace.stacks.size() || !seen.insert(request.stack).second) continue;
        for (Frame frame : trace.stacks[(size_t)request.stack]) if (frameModule(frame) < trace.modules.size()) modules.insert(frameModule(frame));
    }
    return modules;
}

std::vector<MemoryCost> memoryCosts(const Trace& trace, FrameNamer& namer, const MemoryScope& scope, std::stop_token stop)
{
    struct Sum { MemoryCost cost; std::unordered_map<int32_t, uint64_t> stacks; };
    std::vector<Sum> sums;
    std::map<std::pair<uint32_t, std::string>, size_t> byFunction;
    std::map<std::pair<uint32_t, int32_t>, size_t> byStack;         // naming a stack is slow, and many requests share one
    auto sumOf = [&](const MemoryRequest& request) -> size_t
    {
        const auto [known, added] = byStack.try_emplace({ request.process, request.stack });
        if (!added) return known->second;
        std::string function;
        if (request.stack >= 0 && (size_t)request.stack < trace.stacks.size())
            for (Frame frame : trace.stacks[(size_t)request.stack])
            {
                const std::string& name = namer.name(frame);
                if (function.empty() || !isSystemFunction(name)) function = name;
                if (!isSystemFunction(name)) break;
            }
        const auto [sum, isNew] = byFunction.try_emplace({ request.process, function }, sums.size());
        if (isNew) sums.push_back({ { .process = request.process, .function = function } });
        return known->second = sum->second;
    };

    // What each program holds, by address. A program can free only a part of a block.
    struct Piece { uint64_t bytes; size_t sum; };
    std::unordered_map<uint32_t, std::map<uint64_t, Piece>> held;
    size_t seen = 0;
    for (const MemoryRequest& request : trace.memoryRequests)
    {
        if (++seen % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        if (!wanted(scope, request)) continue;
        auto& pieces = held[request.process];
        const uint64_t end = request.address + request.bytes;
        // Whatever was there before is gone: freed, or requested again at the same address.
        auto it = pieces.lower_bound(request.address);
        if (it != pieces.begin() && std::prev(it)->first + std::prev(it)->second.bytes > request.address) --it;
        while (it != pieces.end() && it->first < end)
        {
            const auto [address, piece] = *it;
            it = pieces.erase(it);
            const uint64_t pieceEnd = address + piece.bytes;
            sums[piece.sum].cost.kept -= std::min(end, pieceEnd) - std::max(request.address, address);
            if (address < request.address) pieces[address] = { request.address - address, piece.sum };
            if (pieceEnd > end) pieces[end] = { pieceEnd - end, piece.sum };
        }
        if (request.freed) continue;
        const size_t index = sumOf(request);
        Sum& sum = sums[index];
        ++sum.cost.requests;
        sum.cost.bytes += request.bytes;
        sum.cost.kept += request.bytes;
        sum.stacks[request.stack] += request.bytes;
        if (request.bytes) pieces[request.address] = { request.bytes, index };
    }

    std::vector<MemoryCost> costs;
    for (Sum& sum : sums)
    {
        const auto most = std::ranges::max_element(sum.stacks, [](const auto& a, const auto& b) { return a.second != b.second ? a.second < b.second : a.first > b.first; });
        if (most != sum.stacks.end()) sum.cost.stack = most->first;
        costs.push_back(std::move(sum.cost));
    }
    std::ranges::stable_sort(costs, [](const MemoryCost& a, const MemoryCost& b) { return a.kept != b.kept ? a.kept > b.kept : a.bytes > b.bytes; });
    return costs;
}
}

#include "analysis/function_costs.h"
#include "analysis/function_ids.h"

#include <algorithm>
#include <utility>

namespace kprof
{
namespace
{
struct Presence
{
    std::vector<uint32_t> self;     // by identifier: samples whose instruction belongs to it
    std::vector<uint32_t> total;    // by identifier: samples in which it appears
};

constexpr size_t kStopCheckEvery = 4096;       // samples between two looks at the stop token

// idsOf(address, whether it is a return address) gives small integers (functions, a module...), the innermost first.
template <class IdsOf>
Presence countPresence(const Trace& trace, std::span<const uint32_t> samples, IdsOf&& idsOf, std::stop_token stop = {})
{
    // Samples share stacks, so each stack is translated once and without duplicates.
    struct Range { size_t begin = 0, end = 0; bool translated = false; };
    std::vector<Range> ranges(trace.stacks.size());
    std::vector<uint32_t> ids;
    std::vector<int32_t> lastStack; // last stack in which each identifier was seen

    auto touch = [&](uint32_t id)
    {
        if (id >= lastStack.size()) lastStack.resize(id + 1, -1);
    };
    auto translate = [&](int32_t stack)
    {
        if (stack < 0 || ranges[stack].translated) return;
        size_t begin = ids.size();
        bool called = false;                // every address but the first is where a call will return to
        for (Frame frame : trace.stacks[stack])
        {
            for (uint32_t id : idsOf(frame, std::exchange(called, true)))
            {
                touch(id);
                if (lastStack[id] == stack) continue;
                lastStack[id] = stack;
                ids.push_back(id);
            }
        }
        ranges[stack] = { begin, ids.size(), true };
    };

    std::vector<uint32_t> leaves;
    leaves.reserve(samples.size());
    for (uint32_t index : samples)
    {
        if (leaves.size() % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        const Sample& sample = trace.samples[index];
        for (uint32_t id : idsOf(sample.ip, false)) touch(id);
        leaves.push_back(idsOf(sample.ip, false).front());
        translate(sample.kernelStack);
        translate(sample.userStack);
    }

    Presence counts{ std::vector<uint32_t>(lastStack.size()), std::vector<uint32_t>(lastStack.size()) };
    std::vector<uint32_t> lastSample(lastStack.size(), UINT32_MAX);
    for (uint32_t n = 0; n < samples.size(); ++n)
    {
        if (n % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        auto visit = [&](uint32_t id)
        {
            if (lastSample[id] == n) return;
            lastSample[id] = n;
            ++counts.total[id];
        };
        auto visitStack = [&](int32_t stack)
        {
            if (stack < 0) return;
            for (size_t i = ranges[stack].begin; i < ranges[stack].end; ++i) visit(ids[i]);
        };

        // The sampled instruction always counts, because the stack may be missing or may not include it, and the
        // total can never be less than the self count.
        ++counts.self[leaves[n]];
        for (uint32_t id : idsOf(trace.samples[samples[n]].ip, false)) visit(id);
        visitStack(trace.samples[samples[n]].kernelStack);
        visitStack(trace.samples[samples[n]].userStack);
    }
    return counts;
}

std::vector<FunctionCost> topBy(std::vector<FunctionCost> costs, size_t count, uint32_t FunctionCost::* key)
{
    count = std::min(count, costs.size());
    // The name breaks ties so that the report is always the same.
    std::partial_sort(costs.begin(), costs.begin() + count, costs.end(), [key](const FunctionCost& a, const FunctionCost& b)
    {
        return a.*key != b.*key ? a.*key > b.*key : a.name < b.name;
    });
    costs.resize(count);
    return costs;
}
}

std::vector<FunctionCost> functionCosts(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, std::stop_token stop)
{
    FunctionIds ids(namer);
    Presence counts = countPresence(trace, samples, ids, stop);

    std::vector<FunctionCost> costs;
    costs.reserve(counts.total.size());
    for (uint32_t id = 0; id < counts.total.size(); ++id)
        costs.push_back({ std::string(ids.name(id)), counts.self[id], counts.total[id], ids.alwaysInlined(id) });
    return costs;
}

std::vector<FunctionCost> topBySelf(std::vector<FunctionCost> costs, size_t count)
{
    return topBy(std::move(costs), count, &FunctionCost::self);
}

std::vector<FunctionCost> topByTotal(std::vector<FunctionCost> costs, size_t count)
{
    return topBy(std::move(costs), count, &FunctionCost::total);
}

std::unordered_set<uint32_t> relevantModules(const Trace& trace, std::span<const uint32_t> samples, double minRatio)
{
    // All the code without a module gets one last identifier, which is then ignored: it cannot be symbolized.
    const uint32_t moduleCount = (uint32_t)trace.modules.size();
    uint32_t module = 0;
    Presence counts = countPresence(trace, samples, [&](Frame frame, bool) {
        module = std::min(frameModule(frame), moduleCount);
        return std::span<const uint32_t>(&module, 1);
    });

    std::unordered_set<uint32_t> modules;
    for (uint32_t id = 0; id < std::min<size_t>(moduleCount, counts.total.size()); ++id)
        if (counts.total[id] && (double)counts.total[id] / (double)samples.size() >= minRatio) modules.insert(id);
    return modules;
}
}

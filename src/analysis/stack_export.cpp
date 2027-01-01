#include "analysis/stack_export.h"
#include "base/json.h"

#include <algorithm>
#include <format>
#include <ranges>

namespace kprof
{
namespace
{
constexpr std::string_view kNoStack = "(no stack)";

// Calls visit(functions from the root, weight) for each stack that ends somewhere.
template <class Visit> void forEachStack(const CallTree& tree, Visit visit)
{
    std::vector<uint32_t> stack;
    for (const CallTreeNode& node : tree.nodes() | std::views::drop(1))
    {
        stack.resize(node.depth - 1);
        stack.push_back(node.function);
        if (node.self > 0) visit(stack, node.self);
    }
}
}

StackUnits stackUnits(const Trace& trace, bool waiting, bool folded)
{
    if (waiting) return { folded ? "microseconds" : "milliseconds", (folded ? 1e6 : 1e3) / (double)trace.frequency };
    // Without a constant rate, the time that a sample stands for is not known.
    if (folded || trace.mixedIntervals || !trace.interval100ns) return { "none", 1 };
    return { "milliseconds", trace.sampleMs() };
}

std::string foldedStacks(const CallTree& tree, StackUnits units)
{
    std::vector<std::string> names;
    for (uint32_t i = 0; i < tree.functionCount(); ++i)
    {
        // The format has no way to escape its separator.
        names.push_back(tree.functionName(i));
        std::ranges::replace_if(names.back(), [](unsigned char c) { return c < 0x20; }, ' ');
        std::ranges::replace(names.back(), ';', ':');
    }
    std::string out;
    auto weight = [&](int64_t value) { return std::max((long long)((double)value * units.perWeight + 0.5), 1ll); };
    if (tree.nodes()[0].self > 0) out += std::format("{} {}\n", kNoStack, weight(tree.nodes()[0].self));
    forEachStack(tree, [&](const std::vector<uint32_t>& stack, int64_t own) {
        for (size_t i = 0; i < stack.size(); ++i) out.append(i ? ";" : "").append(names[stack[i]]);
        out += std::format(" {}\n", weight(own));
    });
    return out;
}

std::string speedscopeStacks(const CallTree& tree, StackUnits units, std::string_view title)
{
    std::string frames, samples, weights;
    for (uint32_t i = 0; i < tree.functionCount(); ++i) frames += std::format("{{\"name\":\"{}\"}},", jsonEscaped(tree.functionName(i)));
    frames += std::format("{{\"name\":\"{}\"}}", kNoStack);

    int64_t total = 0;
    auto add = [&](std::string_view stack, int64_t own) {
        samples += std::format("{}[{}]", samples.empty() ? "" : ",", stack);
        weights += std::format("{}{}", weights.empty() ? "" : ",", (double)own * units.perWeight);
        total += own;
    };
    if (tree.nodes()[0].self > 0) add(std::to_string(tree.functionCount()), tree.nodes()[0].self);
    forEachStack(tree, [&](const std::vector<uint32_t>& stack, int64_t own) {
        std::string list;
        for (uint32_t function : stack) list += (list.empty() ? "" : ",") + std::to_string(function);
        add(list, own);
    });
    return std::format("{{\"$schema\":\"https://www.speedscope.app/file-format-schema.json\",\"exporter\":\"Kernel-Profiler\",\"name\":\"{0}\","
        "\"shared\":{{\"frames\":[{1}]}},\"profiles\":[{{\"type\":\"sampled\",\"name\":\"{0}\",\"unit\":\"{2}\",\"startValue\":0,\"endValue\":{3},"
        "\"samples\":[{4}],\"weights\":[{5}]}}]}}\n", jsonEscaped(title), frames, units.name, (double)total * units.perWeight, samples, weights);
}
}

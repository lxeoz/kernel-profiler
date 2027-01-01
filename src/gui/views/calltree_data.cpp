#include "gui/views/calltree_data.h"

#include <algorithm>
#include <string_view>

namespace kprof::gui
{
namespace
{
uint64_t mix(uint64_t x)
{
    x ^= x >> 32;
    x *= 0x9E3779B97F4A7C15ull;
    return x ^ x >> 29;
}

std::vector<uint32_t> threadsIn(const Trace& trace, const Scope& scope)
{
    if (scope.thread) return { *scope.thread };
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < trace.threads.size(); ++i)
        if (!scope.process || trace.threads[i].process == *scope.process) out.push_back(i);
    return out;
}

TreeData buildTree(const AnalysisContext& context, const TreeKey& key, std::stop_token stop)
{
    const Trace& trace = context.trace();
    TreeData data{ .scope = key.scope };
    if (key.time == TreeTime::Cpu)
    {
        const std::vector<uint32_t> samples = samplesIn(trace, key.scope, stop);
        if (stop.stop_requested()) return data;
        data.samples = samples.size();
        data.tree = sampleCallTree(trace, samples, context.names(), key.order);
    }
    else
    {
        data.switchStacks = std::ranges::any_of(trace.schedule.runs, [](const Run& run) { return run.stack >= 0; });
        if (!data.switchStacks || stop.stop_requested()) return data;
        const std::vector<uint32_t> threads = threadsIn(trace, key.scope);
        data.threads = (size_t)std::ranges::count_if(threads, [&](uint32_t thread) { return !trace.schedule.ofThread(thread).empty(); });
        data.tree = waitCallTree(trace, threads, { key.scope.range.t0, key.scope.range.t1 }, context.names(), GapPart::Waiting, key.order);
    }
    if (stop.stop_requested()) return data;

    const CallTree& tree = data.tree;
    data.functions = tree.functionTotals();
    const CodeKinds kinds(trace);
    std::vector<uint64_t> hashes;
    for (uint32_t i = 0; i < tree.functionCount(); ++i)
    {
        data.kinds.push_back(kinds.of(tree.functionName(i)));
        data.labels.push_back(shortName(tree.functionName(i)));
        hashes.push_back(nameHash(tree.functionName(i)));
    }
    data.path.resize(tree.nodes().size());
    for (size_t i = 1; i < tree.nodes().size(); ++i)
    {
        const CallTreeNode& node = tree.nodes()[i];
        data.path[i] = childPath(data.path[node.parent], hashes[node.function]);
    }
    return data;
}

std::vector<Neighbor> heaviestFirst(const std::vector<int64_t>& weights, int64_t other)
{
    std::vector<Neighbor> out;
    for (uint32_t i = 0; i < weights.size(); ++i)
        if (weights[i] > 0) out.push_back({ i, weights[i] });
    if (other > 0) out.push_back({ kNoIndex, other });
    std::ranges::stable_sort(out, std::ranges::greater{}, &Neighbor::weight);
    return out;
}
}

uint64_t nameHash(const std::string& name) { return mix(std::hash<std::string>{}(name)); }
uint64_t childPath(uint64_t parent, uint64_t name) { return mix(parent + name); }

uint32_t TreeData::findFunction(std::string_view name) const
{
    for (uint32_t i = 0; i < tree.functionCount(); ++i)
        if (tree.functionName(i) == name) return i;
    return kNoIndex;
}

const TreeData* TreeQueries::get(ViewContext& context, TreeTime time, CallOrder order)
{
    TreeKey key{ scopeOf(context.selection()), time, order };
    if (time == TreeTime::Waiting)
    {
        key.scope.cpu.reset();      // a blocked thread is on no CPU
        if (!key.scope.process && !key.scope.thread) return nullptr;
    }
    return queries_[index(time, order)].get(context.document(), key, UsesNames::Yes,
        [key](const AnalysisContext& c, std::stop_token stop) { return buildTree(c, key, stop); });
}

bool drawTreeState(ViewContext& context, TreeTime time, const TreeData* data, const Query<TreeKey, TreeData>& query)
{
    const Selection& selection = context.selection();
    if (time == TreeTime::Waiting && !selection.process && !selection.thread)
    {
        emptyState("Choose a process or a thread", "Threads spend most of their lives waiting. Adding up those of every process says nothing: pick the game, or better, one of its threads.");
        return false;
    }
    if (!data)
    {
        if (query.error().empty()) emptyState("Calculating…", "Grouping the call stacks.");
        else emptyState("Calculation failed", query.error());
        return false;
    }
    if (time == TreeTime::Waiting && !data->switchStacks)
    {
        emptyState("This capture does not say where threads waited",
            "It was recorded without call stacks in the context switches, as \"Less detail\" does, to disturb the game less. Record with \"Everything\" and with \"Where each thread waited\" on to see it.");
        return false;
    }
    if (data->tree.total() == 0)
    {
        if (time == TreeTime::Waiting) emptyState("No waiting here", "The selected threads were never blocked in this time range, or they ran only once.");
        else emptyState("No samples here", "Nothing in the selection used the CPU long enough to be sampled. Widen the time range or remove a filter.");
        return false;
    }
    return true;
}

std::string describeTree(const Trace& trace, const Selection& selection, TreeTime time, const TreeData* data)
{
    Scope scope = data ? data->scope : scopeOf(selection);
    if (time == TreeTime::Waiting) scope.cpu.reset();
    std::string out = describeScope(trace, scope);
    if (!data) return out;
    if (time == TreeTime::Cpu) return out + " · " + formatCount(data->samples) + (data->samples == 1 ? " sample" : " samples");
    if (!data->switchStacks) return out;
    out += " · " + formatDuration(trace, data->tree.total()) + " waiting";
    return data->threads > 1 ? out + " in " + formatCount(data->threads) + " threads" : out;
}

std::vector<Notice> treeNotices(const ViewContext& context, TreeTime time, const TreeData* data)
{
    std::vector<Notice> out;
    if (!data) return out;
    if (time == TreeTime::Cpu)
    {
        if (auto notice = fewSamplesNotice(data->samples)) out.push_back(std::move(*notice));
        if (auto notice = unsampledNotice(context.trace(), context.usage(), data->scope)) out.push_back(std::move(*notice));
        return out;
    }
    if (data->threads > 1)
        out.push_back({ "Several threads added up", "Threads wait at the same time, so the sum can exceed the time range, and the ones that are always asleep outweigh the rest. Select one thread to see what held it back.", false });
    if (int64_t missing = data->tree.nodes()[0].self; missing * 100 > data->tree.total())
        out.push_back({ formatPercent((double)missing, (double)data->tree.total()) + " without a stack", "Part of the waiting has no recorded call stack. It counts towards the total but appears nowhere below." });
    return out;
}

TreeTime timeSelector(TreeTime current)
{
    return (TreeTime)segmented("time", (int)current, {
        { "CPU time", "Where the code was running, by sampling." },
        { "Waiting time", "Where threads were blocked, and for how long: exact, from the context switches.\nDoes not include time ready but without a CPU." } });
}

std::string formatWeight(const Trace& trace, TreeTime time, int64_t weight)
{
    if (time == TreeTime::Waiting) return formatDuration(trace, weight);
    if (trace.mixedIntervals) return formatCount((uint64_t)weight) + (weight == 1 ? " sample" : " samples");
    // Shows no more precision than sampling has.
    const double ms = (double)weight * trace.sampleMs();
    if (trace.sampleMs() < 0.5) return formatMs(ms);
    return formatCount((uint64_t)(ms + 0.5)) + " ms";
}

Neighbors neighborsOf(const CallTree& tree, uint32_t function)
{
    const std::vector<CallTreeNode>& nodes = tree.nodes();
    std::vector<int64_t> callers(tree.functionCount()), callees(tree.functionCount());
    int64_t fromRoot = 0, own = 0;

    // inside[i]: weight of the branch of i that goes through the function
    std::vector<int64_t> inside(nodes.size());
    for (size_t i = nodes.size(); --i > 0;)
    {
        if (nodes[i].function == function) inside[i] = nodes[i].total;
        inside[nodes[i].parent] += inside[i];
    }

    uint32_t insideUntil = 0;
    for (uint32_t i = 1; i < nodes.size(); ++i)
    {
        const CallTreeNode& node = nodes[i];
        if (node.function != function)
        {
            if (nodes[node.parent].function == function) callees[node.function] += node.total - inside[i];
            continue;
        }
        own += node.self;
        if (i < insideUntil) continue;
        insideUntil = node.subtreeEnd;
        (node.parent ? callers[nodes[node.parent].function] : fromRoot) += node.total;
    }
    return { heaviestFirst(callers, fromRoot), heaviestFirst(callees, own) };
}
}

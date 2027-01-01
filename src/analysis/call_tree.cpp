#include "analysis/call_tree.h"
#include "analysis/function_ids.h"

#include <algorithm>
#include <numeric>
#include <optional>

namespace kprof
{
namespace
{
uint64_t mix(uint64_t x)
{
    x ^= x >> 32;
    x *= 0x9E3779B97F4A7C15ull;
    return x ^ x >> 29;
}
}

// Accumulates weighted stacks and builds the tree at the end.
class CallTreeBuilder
{
public:
    CallTreeBuilder(const Trace& trace, FrameNamer& namer, CallOrder order)
        : trace_(trace), ids_(namer), order_(order), slots_(1024, kNoIndex), stacks_(trace.stacks.size())
    {
    }

    // Only adds up: many samples share a stack, and each distinct stack is translated once at the end.
    // Returns the number of the stack, for leafOf.
    uint32_t add(int32_t kernelStack, int32_t userStack, std::optional<Frame> ip, int64_t weight)
    {
        Path path{ kernelStack, userStack, ip, weight };
        const size_t slot = find(path);
        if (slots_[slot] != kNoIndex)
        {
            paths_[slots_[slot]].weight += weight;
            return slots_[slot];
        }
        slots_[slot] = (uint32_t)paths_.size();
        paths_.push_back(path);
        const uint32_t added = (uint32_t)paths_.size() - 1;
        if (paths_.size() * 2 <= slots_.size()) return added;
        slots_.assign(slots_.size() * 4, kNoIndex);
        for (uint32_t i = 0; i < paths_.size(); ++i) slots_[find(paths_[i])] = i;
        return added;
    }

    // The node where a stack ends. Only after finish().
    uint32_t leafOf(uint32_t stack) const { return leaves_[stack]; }

    CallTree finish()
    {
        insertAll();
        // A child is always created after its parent.
        for (Draft& node : drafts_) node.total = node.self;
        for (size_t i = drafts_.size(); --i > 0;) drafts_[drafts_[i].parent].total += drafts_[i].total;

        CallTree tree;
        tree.order_ = order_;
        tree.names_.reserve(functions_);
        for (uint32_t id = 0; id < functions_; ++id)
        {
            tree.names_.emplace_back(ids_.name(id));
            tree.inlined_.push_back(ids_.alwaysInlined(id));
        }
        const std::vector<uint32_t> numbers = arrange(tree);
        for (uint32_t& leaf : leaves_) leaf = numbers[leaf];
        return tree;
    }

private:
    struct Path
    {
        int32_t kernelStack, userStack;
        std::optional<Frame> ip;
        int64_t weight;
        bool sameStack(const Path& other) const
        {
            return kernelStack == other.kernelStack && userStack == other.userStack && ip == other.ip;
        }
    };
    struct Range { size_t begin = 0, end = 0; size_t leaf = 0; bool translated = false; };     // leaf: how many functions its first address stands for
    struct Functions { std::span<const uint32_t> all; size_t leaf = 0; };
    struct Draft { uint32_t parent, function; int64_t self, total; };
    struct Sequence { size_t begin, end; int64_t weight; uint32_t path; };

    // Open addressing over paths_: with a million samples it is clearly faster than unordered_map.
    size_t find(const Path& path) const
    {
        const size_t mask = slots_.size() - 1;
        size_t slot = (size_t)mix(mix((uint64_t)(uint32_t)path.kernelStack << 32 | (uint32_t)path.userStack) + path.ip.value_or(0)) & mask;
        while (slots_[slot] != kNoIndex && !paths_[slots_[slot]].sameStack(path)) slot = (slot + 1) & mask;
        return slot;
    }

    // Appends the functions at an address and returns how many: an inlined function counts as a call.
    size_t append(Frame frame, bool returnAddress, std::vector<uint32_t>& out)
    {
        const std::span<const uint32_t> ids = ids_(frame, returnAddress);
        for (uint32_t id : ids) functions_ = std::max(functions_, id + 1);
        out.insert(out.end(), ids.begin(), ids.end());
        return ids.size();
    }

    Functions translate(int32_t stack)
    {
        if (stack < 0 || (size_t)stack >= stacks_.size()) return {};
        Range& range = stacks_[stack];
        if (!range.translated)
        {
            range.begin = frames_.size();
            // Every address but the first is where a call will return to.
            for (Frame frame : trace_.stacks[stack])
                if (const size_t count = append(frame, range.leaf != 0, frames_); !range.leaf) range.leaf = count;
            range.end = frames_.size();
            range.translated = true;
        }
        return { std::span(frames_).subspan(range.begin, range.end - range.begin), range.leaf };
    }

    // Appends the functions of the path to steps_, starting at the tree root.
    Sequence walkPath(uint32_t index)
    {
        // From the leaf to the root of the stack. If the stack does not start with the sampled
        // instruction, or there is no stack, the instruction is the leaf, just as in functionCosts.
        const Path& path = paths_[index];
        const size_t begin = steps_.size();
        bool top = path.ip.has_value();
        if (top) append(*path.ip, false, steps_);
        for (int32_t stack : { path.kernelStack, path.userStack })
        {
            auto [functions, leaf] = translate(stack);
            if (functions.empty()) continue;
            if (top && functions[leaf - 1] == steps_.back()) functions = functions.subspan(leaf);
            top = false;
            steps_.insert(steps_.end(), functions.begin(), functions.end());
        }
        if (order_ == CallOrder::Callees) std::reverse(steps_.begin() + begin, steps_.end());
        return { begin, steps_.size(), path.weight, index };
    }

    // With the paths sorted, each one only shares nodes with the previous one. Remembering those is
    // enough, and children never have to be looked up.
    void insertAll()
    {
        std::vector<Sequence> sequences;
        sequences.reserve(paths_.size());
        for (uint32_t i = 0; i < paths_.size(); ++i) sequences.push_back(walkPath(i));
        leaves_.resize(paths_.size());
        auto steps = [this](const Sequence& s) { return std::span(steps_).subspan(s.begin, s.end - s.begin); };
        std::ranges::sort(sequences, [&](const Sequence& a, const Sequence& b) { return std::ranges::lexicographical_compare(steps(a), steps(b)); });

        std::vector<uint32_t> open{ 0 };        // node at each level of the previous path
        std::span<const uint32_t> previous;
        for (const Sequence& sequence : sequences)
        {
            std::span<const uint32_t> current = steps(sequence);
            const size_t shared = std::ranges::mismatch(previous, current).in2 - current.begin();
            open.resize(shared + 1);
            for (uint32_t function : current.subspan(shared))
            {
                drafts_.push_back({ open.back(), function, 0, 0 });
                open.push_back((uint32_t)drafts_.size() - 1);
            }
            drafts_[open.back()].self += sequence.weight;
            leaves_[sequence.path] = open.back();
            previous = current;
        }
    }

    // Sorts the children and renumbers in preorder, without recursion because a stack can be very deep.
    // Returns the new number of each draft.
    std::vector<uint32_t> arrange(CallTree& tree) const
    {
        // Ranking the names breaks ties without comparing strings over and over.
        std::vector<uint32_t> byName(functions_), rank(functions_);
        std::iota(byName.begin(), byName.end(), 0);
        std::ranges::sort(byName, [&](uint32_t a, uint32_t b) { return tree.names_[a] < tree.names_[b]; });
        for (uint32_t i = 0; i < functions_; ++i) rank[byName[i]] = i;

        std::vector<uint32_t> offsets(drafts_.size() + 1), children(drafts_.size());
        for (size_t i = 1; i < drafts_.size(); ++i) ++offsets[drafts_[i].parent + 1];
        std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
        std::vector<uint32_t> next(offsets.begin(), offsets.end() - 1);
        for (uint32_t i = 1; i < drafts_.size(); ++i) children[next[drafts_[i].parent]++] = i;

        std::vector<CallTreeNode>& nodes = tree.nodes_;
        nodes.clear();
        nodes.reserve(drafts_.size());
        struct Pending { uint32_t draft, parent; };
        std::vector<Pending> pending{ { 0, kNoIndex } };
        std::vector<uint32_t> lastChild(drafts_.size(), kNoIndex), numbers(drafts_.size());
        while (!pending.empty())
        {
            auto [draft, parent] = pending.back();
            pending.pop_back();
            const uint32_t index = (uint32_t)nodes.size();
            const Draft& source = drafts_[draft];
            numbers[draft] = index;
            nodes.push_back({ .parent = parent, .subtreeEnd = index + 1, .function = source.function,
                .depth = parent == kNoIndex ? 0 : nodes[parent].depth + 1, .self = source.self, .total = source.total });
            if (parent != kNoIndex)
            {
                (lastChild[parent] == kNoIndex ? nodes[parent].firstChild : nodes[lastChild[parent]].nextSibling) = index;
                lastChild[parent] = index;
            }

            // Last in, first out: sort from lightest to heaviest.
            auto begin = children.begin() + offsets[draft], end = children.begin() + offsets[draft + 1];
            std::sort(begin, end, [&](uint32_t a, uint32_t b)
            {
                const Draft& x = drafts_[a];
                const Draft& y = drafts_[b];
                return x.total != y.total ? x.total < y.total : rank[x.function] > rank[y.function];
            });
            for (auto it = begin; it != end; ++it) pending.push_back({ *it, index });
        }
        for (size_t i = nodes.size(); --i > 0;)
            nodes[nodes[i].parent].subtreeEnd = std::max(nodes[nodes[i].parent].subtreeEnd, nodes[i].subtreeEnd);
        return numbers;
    }

    const Trace& trace_;
    FunctionIds ids_;
    CallOrder order_;
    uint32_t functions_ = 0;
    std::vector<Path> paths_;           // in order of appearance
    std::vector<uint32_t> slots_;       // open addressing table of indices into paths_
    std::vector<Range> stacks_;         // per stack in the trace: its range in frames_
    std::vector<uint32_t> frames_;      // stacks translated to functions
    std::vector<uint32_t> steps_;       // full paths, one after another
    std::vector<uint32_t> leaves_;      // per path
    std::vector<Draft> drafts_{ { kNoIndex, kNoIndex, 0, 0 } };
};

std::vector<FunctionWeight> CallTree::functionTotals() const
{
    std::vector<FunctionWeight> weights(names_.size());
    // Only the outermost occurrence of each function in each branch counts.
    std::vector<uint32_t> insideUntil(names_.size(), 0);
    for (uint32_t i = 1; i < nodes_.size(); ++i)
    {
        const CallTreeNode& node = nodes_[i];
        FunctionWeight& weight = weights[node.function];
        if (order_ == CallOrder::Callees) weight.self += node.self;
        else if (node.depth == 1) weight.self += node.total;
        if (i < insideUntil[node.function]) continue;
        insideUntil[node.function] = node.subtreeEnd;
        weight.total += node.total;
    }
    return weights;
}

std::vector<uint32_t> selectSamples(const Trace& trace, const SampleFilter& filter)
{
    std::vector<uint32_t> selected;
    const auto first = std::ranges::lower_bound(trace.samples, filter.range.t0, {}, &Sample::time);
    for (uint32_t i = (uint32_t)(first - trace.samples.begin()); i < trace.samples.size(); ++i)
    {
        const Sample& sample = trace.samples[i];
        if (sample.time >= filter.range.t1) break;
        if (filter.thread != kNoIndex && sample.thread != filter.thread) continue;
        if (filter.process != kNoIndex && trace.threads[sample.thread].process != filter.process) continue;
        selected.push_back(i);
    }
    return selected;
}

CallTree sampleCallTree(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, CallOrder order, std::vector<uint32_t>* leaves)
{
    CallTreeBuilder builder(trace, namer, order);
    if (leaves) leaves->clear();
    for (uint32_t index : samples)
    {
        const Sample& sample = trace.samples[index];
        const uint32_t stack = builder.add(sample.kernelStack, sample.userStack, sample.ip, 1);
        if (leaves) leaves->push_back(stack);
    }
    CallTree tree = builder.finish();
    if (leaves) for (uint32_t& leaf : *leaves) leaf = builder.leafOf(leaf);
    return tree;
}

CallTree waitCallTree(const Trace& trace, std::span<const uint32_t> threads, TickRange range, FrameNamer& namer,
    GapPart part, CallOrder order)
{
    CallTreeBuilder builder(trace, namer, order);
    for (uint32_t thread : threads)
    {
        std::span<const uint32_t> runs = trace.schedule.ofThread(thread);
        for (size_t k = 1; k < runs.size(); ++k)
        {
            ThreadGap gap = threadGap(trace, thread, k);
            int64_t t0 = std::max(part == GapPart::Ready ? gap.ready : gap.t0, range.t0);
            int64_t t1 = std::min(part == GapPart::Waiting ? gap.ready : gap.t1, range.t1);
            if (t1 > t0) builder.add(trace.schedule.runs[runs[k]].stack, -1, {}, t1 - t0);
        }
    }
    return builder.finish();
}
}

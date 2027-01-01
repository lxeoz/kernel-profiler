#pragma once
#include "analysis/lane_index.h"
#include "model/frame_namer.h"

// Call trees built from stacks: by samples of CPU time, or by time spent waiting.
namespace kprof
{
struct CallTreeNode
{
    uint32_t parent = kNoIndex;
    uint32_t firstChild = kNoIndex;     // the heaviest; ties go by name
    uint32_t nextSibling = kNoIndex;
    uint32_t subtreeEnd = 0;            // the descendants of i are nodes (i, subtreeEnd)
    uint32_t function = kNoIndex;
    uint32_t depth = 0;
    int64_t self = 0;                   // weight of the stacks that end here
    int64_t total = 0;                  // weight of the stacks that go through here
};

struct FunctionWeight
{
    int64_t self = 0, total = 0;        // as in functionCosts: once per sample
};

enum class CallOrder : uint8_t
{
    Callees,        // under each function, what it called: from the root of the stack to the leaf
    Callers,        // under each function, who called it
};

// Nodes in preorder: a parent always comes first and each branch is a contiguous range, so a view
// can skip one it does not show by jumping to subtreeEnd. Node 0 is the root and not a function: its
// total is the weight of everything, and its self is the weight of what had no stack.
class CallTree
{
public:
    const std::vector<CallTreeNode>& nodes() const { return nodes_; }
    CallOrder order() const { return order_; }
    int64_t total() const { return nodes_[0].total; }
    size_t functionCount() const { return names_.size(); }
    const std::string& functionName(uint32_t function) const { return names_[function]; }
    const std::vector<std::string>& functionNames() const { return names_; }
    // Whether it only appears inlined into other functions.
    bool functionInlined(uint32_t function) const { return inlined_[function]; }
    // By function id. Adding up the nodes instead would count recursion more than once.
    std::vector<FunctionWeight> functionTotals() const;

private:
    friend class CallTreeBuilder;
    std::vector<CallTreeNode> nodes_ = std::vector<CallTreeNode>(1, CallTreeNode{ .subtreeEnd = 1 });
    std::vector<std::string> names_;    // copies: the tree outlives the FrameNamer
    std::vector<bool> inlined_;
    CallOrder order_ = CallOrder::Callees;
};

struct SampleFilter
{
    uint32_t process = kNoIndex;        // kNoIndex = all
    uint32_t thread = kNoIndex;
    TickRange range;
};
std::vector<uint32_t> selectSamples(const Trace& trace, const SampleFilter& filter);

// Weight = samples. A sample without a stack counts its instruction. leaves, if given, gets the node
// where each of those samples ends.
CallTree sampleCallTree(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer,
    CallOrder order = CallOrder::Callees, std::vector<uint32_t>* leaves = nullptr);

enum class GapPart : uint8_t
{
    Whole,          // the whole gap between two runs
    Waiting,        // only until it was woken
    Ready,          // only while ready without a CPU
};
// Weight = ticks that each thread spent off the CPU between two runs, clipped to the range, on the
// stack it resumed with, which is where it had been waiting.
CallTree waitCallTree(const Trace& trace, std::span<const uint32_t> threads, TickRange range, FrameNamer& namer,
    GapPart part = GapPart::Whole, CallOrder order = CallOrder::Callees);
}

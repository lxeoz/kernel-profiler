#pragma once
#include "analysis/call_tree.h"
#include "gui/views/functions_scope.h"

#include <array>

// Call trees as the views use them: calculated in the background, with stable node identities
// and the color of each function.
namespace kprof::gui
{
enum class TreeTime : uint8_t { Cpu, Waiting };

struct TreeKey
{
    Scope scope;
    TreeTime time = TreeTime::Cpu;
    CallOrder order = CallOrder::Callees;
    bool operator==(const TreeKey&) const = default;
};

struct TreeData
{
    Scope scope;                            // what it was calculated for: may lag behind the selection
    CallTree tree;
    // Identity of each node: a hash of the names from the root down to it. Node indices change with
    // every calculation and this does not, so what the user expanded stays expanded.
    std::vector<uint64_t> path;
    std::vector<CodeKind> kinds;            // by function
    std::vector<std::string> labels;        // by function; shortName
    std::vector<FunctionWeight> functions;  // by function
    size_t samples = 0, threads = 0;
    bool switchStacks = false;              // the capture has stacks in its context switches

    uint32_t findFunction(std::string_view name) const;     // kNoIndex if it is not there
};

// The two steps of TreeData::path: the hash of each name, and the identity of a node from that of its parent.
uint64_t nameHash(const std::string& name);
uint64_t childPath(uint64_t parent, uint64_t name);

// The trees of one view. Each kind of time and order has its own query, so that after switching, the
// old tree is never shown under the new title.
class TreeQueries
{
public:
    const TreeData* get(ViewContext& context, TreeTime time, CallOrder order);
    const Query<TreeKey, TreeData>& query(TreeTime time, CallOrder order) const { return queries_[index(time, order)]; }
    static size_t index(TreeTime time, CallOrder order) { return (size_t)time * 2 + (size_t)order; }
private:
    std::array<Query<TreeKey, TreeData>, 4> queries_;
};

// Returns whether there is a tree to show. If not, it draws the reason in its place.
bool drawTreeState(ViewContext& context, TreeTime time, const TreeData* data, const Query<TreeKey, TreeData>& query);

// "game.exe · 36.7–36.8 s · 1,204 samples" and what to keep in mind when reading it.
std::string describeTree(const Trace& trace, const Selection& selection, TreeTime time, const TreeData* data);
std::vector<Notice> treeNotices(const ViewContext& context, TreeTime time, const TreeData* data);
TreeTime timeSelector(TreeTime current);

std::string formatWeight(const Trace& trace, TreeTime time, int64_t weight);

struct Neighbor
{
    uint32_t function = kNoIndex;           // kNoIndex: the root for callers, the function itself for callees
    int64_t weight = 0;
};
// Who called a function and what it called. Each list adds up to its total time: with recursion,
// callers are those of the outermost call and callees those of the innermost one.
struct Neighbors
{
    std::vector<Neighbor> callers, callees; // heaviest first
};
Neighbors neighborsOf(const CallTree& tree, uint32_t function);     // tree in Callees order
}

#pragma once
#include "analysis/stack_profile.h"
#include <algorithm>
#include <optional>

// The CPU time of two captures side by side, call by call. Only what chance cannot explain counts as a difference.
// Even then, part of it may come from the game, which never does exactly the same twice.
namespace kprof
{
// Two captures never have the same length, so their times are compared relative to something.
enum class DiffUnit : uint8_t
{
    PerFrame,           // ms of CPU per frame of the game, adding up all threads and without loads and pauses
    Share,              // of all the CPU time in the scope, from 0 to 1
};

struct ProfileScope
{
    std::optional<uint32_t> process, thread, cpu;       // indices in the profile
    TickRange range;
};

struct ScopeMatch
{
    ProfileScope scope;
    std::string problem;                    // why no match was found; empty if there is one
    std::string note;                       // how it was found, when it is not obvious
};
// The same program and thread in another capture, found by name because PIDs and TIDs change every time. The range is
// not copied: the whole other capture is used.
ScopeMatch matchScope(const StackProfile& profile, const ProfileScope& scope, const StackProfile& other);

// Why the time per frame cannot be calculated for those scopes; empty if it can.
std::string whyNotPerFrame(const StackProfile& before, const ProfileScope& beforeScope, const StackProfile& now, const ProfileScope& nowScope);

struct DiffChange
{
    double before = 0, now = 0;             // in the unit of the comparison
    double needed = 0;                      // the smallest change that could be told from chance, approximately; 0 = not known
    bool proven = false;                    // chance does not explain it

    double difference() const { return now - before; }
    // The difference as a share of the larger value: from -1 (gone) to 1 (new).
    double strength() const { return std::max(before, now) > 0 ? difference() / std::max(before, now) : 0; }
};

struct DiffFunction
{
    uint32_t function = 0;
    DiffChange own, total;                  // in its own code, and including what it calls
};

// A call stack of either capture, as a node of a tree.
struct DiffStack
{
    uint32_t parent = kNoIndex, function = kNoIndex;        // parents come before their children; 0 is the root
    double before = 0, now = 0;             // in its own code
};

struct DiffSide
{
    size_t samples = 0, frames = 0;         // frames: 0 if the unit does not need them
    double withoutStack = 0;                // share of the samples
};

struct ProfileDiff
{
    DiffUnit unit = DiffUnit::PerFrame;
    std::string problem;                    // why everything below is empty; empty if there is a comparison

    // Nodes as in CallTree. The root has up to two children, which are not functions: one for what runs in the second
    // capture, whose width is its time there, and one for what only ran in the first, with its time in that one.
    // Otherwise, a call that is gone would have no width. The callers of something gone are repeated to show where it
    // was. Widths are in the unit of the comparison, multiplied by kWidth.
    static constexpr double kWidth = 1e7;
    std::vector<CallTreeNode> nodes;
    std::vector<DiffChange> totals, owns;   // by node
    std::vector<bool> onlyContext;          // by node: a caller repeated in the gone part, which still runs
    uint32_t nowNode = kNoIndex, goneNode = kNoIndex;       // kNoIndex if there is nothing to show there

    std::vector<DiffStack> stacks;          // everything counted, proven or not
    std::vector<std::string> names;         // by function; empty for nowNode and goneNode
    std::vector<bool> groups;               // by function: several ones together, because they cannot be told apart
    std::vector<DiffFunction> functions;    // sorted by name
    std::vector<std::string> grouped;       // modules with a group that took enough time to mention it
    std::vector<std::string> updated;       // modules that are another version in each capture

    DiffChange whole;
    double goneUnproven = 0;                // what only ran before, but so briefly that it may be chance
    bool noStacks = false;                  // one side has none, so each function is on its own
    DiffSide before, now;
};
// Indices in ProfileDiff::functions of the ones with a proven change, the largest first. part: own or total. In total,
// the callers of a function that changed also change by as much, so the relative change is taken into account.
std::vector<uint32_t> changedFunctions(const ProfileDiff& diff, DiffChange DiffFunction::* part);
// If a stop is requested the result is incomplete.
ProfileDiff compareProfiles(const StackProfile& before, const ProfileScope& beforeScope, const StackProfile& now, const ProfileScope& nowScope,
    DiffUnit unit, std::stop_token stop = {});
}

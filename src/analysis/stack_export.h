#pragma once
#include "analysis/call_tree.h"

// Call trees as files for other tools. They only contain names of functions and modules.
namespace kprof
{
struct StackUnits
{
    const char* name = "none";      // as speedscope calls it: none, milliseconds...
    double perWeight = 1;           // how many of these units each unit of weight of the tree is
};

// For the weights of sampleCallTree or waitCallTree. Folded stacks need whole numbers, so their units are smaller.
StackUnits stackUnits(const Trace& trace, bool waiting, bool folded);

// One line per stack, "caller;called;... count", as flame graph scripts need. The counts are whole numbers.
std::string foldedStacks(const CallTree& tree, StackUnits units);
// JSON for speedscope.app. The stacks are grouped and not in the order in which they happened.
std::string speedscopeStacks(const CallTree& tree, StackUnits units, std::string_view title);
}

#pragma once
#include "analysis/core_change.h"
#include "analysis/counter_totals.h"

// Whether something that ran for longer than usual did more work or did the same work more slowly.
namespace kprof
{
enum class WorkCause : uint8_t
{
    Unknown,            // there are no counters, or they are not clear
    MoreWork,           // more instructions. A loop that waits is work too
    SlowerWork,         // fewer instructions per cycle
    LowerClock,         // fewer cycles per second
    Several             // no single one makes up most of the difference
};

struct WorkChange
{
    WorkCause cause = WorkCause::Unknown;
    std::optional<WorkFigures> usual;       // empty if it normally does hardly any work
    WorkFigures now;
    // By how much each factor multiplied the time. Their product is the whole change.
    double moreWork = 1, slowerWork = 1, lowerClock = 1;
    // Whether they grew enough to explain a good part of the lost speed.
    bool cacheMisses = false, branchMisses = false;
    CoreChange core;                        // of the thread whose time grew most. It does not need counters
};
// usual: of one normal frame, or the average of several.
WorkChange compareWork(const Trace& trace, const CounterTotals& usual, const CounterTotals& now);

std::string_view workKey(WorkCause cause);          // stable, for CSV: more, slower, clock, several; empty if unknown
std::string_view workTitle(WorkCause cause);        // "The same work, but slower"; empty if unknown
// "It ran 12.1 million instructions, about as many as usual, but..." Empty if unknown.
std::string workText(const WorkChange& change);
std::string workText(const Trace& trace, const WorkChange& change);     // adds the kind of CPU where it ran, if it was not the usual one
std::string instructionsText(double count);         // "12.1 million"
}

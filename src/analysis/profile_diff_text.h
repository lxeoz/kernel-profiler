#pragma once
#include "analysis/profile_diff.h"

// A comparison of two captures in words and as files, shared by the window and the console.
namespace kprof
{
std::string diffValue(DiffUnit unit, double value);             // "1.52 ms", "12.3%"
std::string diffAmount(DiffUnit unit, double difference);       // "+0.80 ms", "-1.2 points"
std::string diffPercent(const DiffChange& change);              // "+12%", "new", "gone"
std::string diffHeadline(const ProfileDiff& diff);              // "9.02 ms of CPU per frame, 0.80 ms more than before (+10%)"
// For a change that was not proven: how large it would have to be.
std::string notProvenText(DiffUnit unit, const DiffChange& change);

inline constexpr const char* kOneCaptureText = "The game never does exactly the same twice, so part of the difference may come from that. This shows where to look.";

struct DiffNote
{
    std::string text, detail;               // a few words, and a full explanation
    bool warning = true;                    // false if it is only information and not a reason for distrust
};
// What makes the two captures hard to compare, the most important first.
std::vector<DiffNote> diffNotes(const StackProfile& before, const StackProfile& now, const ProfileDiff& diff);

// One line per stack, "caller;called;... before now", as the scripts for differential flame graphs need.
// The numbers are whole: nanoseconds per frame, or parts per million of the CPU time.
std::string differentialStacks(const ProfileDiff& diff);
// One row per function.
std::string diffCsv(const ProfileDiff& diff);
}

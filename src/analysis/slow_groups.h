#pragma once
#include "analysis/frame_blame.h"

#include <span>
#include <vector>

// Whether slow frames come together in time, more than chance would bring them.
namespace kprof
{
// A group among moments sorted by time.
struct MomentGroup
{
    size_t first = 0, count = 0;            // consecutive moments
    double expected = 0;                    // how many would fall in a stretch as long if they were spread at random
};
// times: sorted, from 0 to `whole`, in any unit. shortest: of the stretches to look at, which double from there up to a quarter
// of the whole. At most `most` groups, by time and without overlaps.
//
// For moments spread at random, the chance of finding any group is below one in twenty. It is a scan statistic: a stretch that
// starts at any of the moments holds k or more of them by chance with a known probability, and adding it up over all the moments
// and all the lengths tried gives a limit for the chance of seeing it anywhere.
std::vector<MomentGroup> groupMoments(std::span<const double> times, double whole, double shortest, size_t most);

struct SlowGroup
{
    int64_t t0 = 0, t1 = 0;                 // from the start of its first slow frame to the end of the last one
    size_t first = 0, count = 0;            // in SequenceBlame::slow
    double expected = 0;                    // slow frames
};
// Slow frames that follow closely are one hitch, and only one that goes on for half a second or more is a group by itself. By time.
std::vector<SlowGroup> findSlowGroups(const Trace& trace, const SequenceBlame& blame);
}

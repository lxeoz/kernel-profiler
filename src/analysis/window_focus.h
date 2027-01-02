#pragma once
#include "model/trace.h"

#include <span>
#include <vector>

// When the user had another program in front of the game. Many games slow themselves down on purpose meanwhile, which looks like a
// problem if nobody says so.
namespace kprof
{
struct AwaySpan
{
    int64_t t0 = 0, t1 = 0;
    uint32_t other = kNoIndex;      // the first program that took its place; kNoIndex = none or not known
};
// By time, inside the capture. Empty if the program was always in front, or if nothing tells.
std::vector<AwaySpan> awaySpans(const Trace& trace, uint32_t process);
// How much of a stretch they cover, from 0 to 1.
double awayShare(std::span<const AwaySpan> spans, int64_t t0, int64_t t1);
}

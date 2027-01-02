#pragma once
#include <cstdint>
#include <string>
#include <vector>

// How the priorities of threads were set while recording. Lists by time; threads are indices into Trace::threads.
namespace kprof
{
// Somebody set the base priority of a thread, from 0 to 31. Windows raises the priority of a thread above it for a moment now and then,
// and that is not here.
struct PriorityChange
{
    int64_t time = 0;
    uint32_t thread = 0;
    uint8_t before = 0, now = 0;
    uint32_t by = UINT32_MAX;       // the thread that set it, which can be the same one; UINT32_MAX = not known
};

// A thread asked the multimedia scheduler of Windows (MMCSS) for priority, or stopped using it.
struct MultimediaChange
{
    int64_t time = 0;
    uint32_t thread = 0;
    bool joined = false;
    std::string task;               // "Pro Audio", "Games"...; empty when it leaves
};

struct Priorities
{
    bool recorded = false;          // if false, `changes` is empty because nobody was looking
    std::vector<PriorityChange> changes;
    // Windows only tells when a thread joins or leaves. One that had joined before the recording is not here until it leaves, so that
    // a thread is missing never means that it does not use MMCSS.
    bool multimediaRecorded = false;
    std::vector<MultimediaChange> multimedia;
};
}

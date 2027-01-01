#pragma once
#include "model/trace.h"

#include <string>
#include <vector>

// The frames of a program with the columns of PresentMon 1.x, which PresentMon 2 still writes with --v1_metrics.
// CapFrameX needs Application, Dropped, TimeInSeconds, MsBetweenPresents and MsBetweenDisplayChange, and the default
// columns of PresentMon 2 do not include Dropped.
namespace kprof
{
struct FramesCsv
{
    std::string text;
    size_t frames = 0;          // rows
};
// One row per Present of a swap chain, except the first one, which has no previous frame to measure from. Unknown
// values are NA. privateWords: see ReportNamesOptions. swapChain: 0 for the main one of the program.
FramesCsv presentMonCsv(const Trace& trace, uint32_t process, const std::vector<std::string>& privateWords, uint64_t swapChain = 0);
}

#pragma once
#include "base/error.h"
#include "model/trace.h"
#include <filesystem>
#include <functional>
#include <stop_token>

namespace kprof
{
// Options of loadTrace.
struct LoadOptions
{
    std::stop_token stop;                       // when stopped, loadTrace returns an error
    std::function<void(double)> progress;       // 0 to 1, from the loading thread
};

// Reads a capture (.etl) and builds the whole model of it. It goes through the file twice: once to know which processes, threads
// and images there are, and once to interpret the activity. The result has no function names except those stored in the capture.
Result<Trace> loadTrace(const std::filesystem::path& file, const LoadOptions& options = {});
}

#pragma once
#include "base/error.h"
#include "model/trace.h"
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <filesystem>
#include <functional>
#include <stop_token>

namespace kprof
{
// Gives the events of a file in time order, with QPC timestamps. `progress` receives 0 to 1. If asked to
// stop, returns an error as soon as the current buffer ends.
Result<TRACE_LOGFILE_HEADER> readEtl(const std::filesystem::path& file, const std::function<void(EVENT_RECORD&)>& handler,
    const std::function<void(double)>& progress, const std::stop_token& stop);

// Whether a file of `size` bytes has everything that its header announces.
FileEnd fileEnd(const TRACE_LOGFILE_HEADER& header, uint64_t size);

std::unexpected<Error> loadCancelled();
}

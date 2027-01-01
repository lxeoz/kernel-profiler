#pragma once
#include "base/error.h"
#include "model/trace.h"
#include "session/document.h"
#include "symbols/symbolizer.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <vector>

// Saves a copy of a capture with the names of its functions, to open it on another PC.
namespace kprof
{
struct CaptureCopyOptions
{
    SymbolOptions symbols;
    bool replace = false;                       // overwrite the target if it exists
    std::function<void(double)> progress;       // 0 to 1
};

struct CaptureCopy
{
    uint64_t bytes = 0;                         // of the copy
    uint64_t added = 0;                         // how many of them are names
    uint32_t modules = 0, functions = 0;        // named
    uint32_t unnamed = 0;                       // modules of the capture whose file is not on this PC
};

SymbolOptions symbolOptions(const NamingOptions& naming);

// The names that this PC knows for the addresses of a capture, as events to add to it.
struct CaptureNames
{
    std::vector<std::vector<uint8_t>> events;
    uint32_t modules = 0, functions = 0, unnamed = 0;       // as in CaptureCopy
};
// called: the modules as the events of the file describe them, if not as in the trace. symbols: with allowDownload, the
// most important ones are downloaded first. largest: the most bytes of an event.
CaptureNames gatherNames(const Trace& trace, const std::vector<Module>& called, const SymbolOptions& symbols, size_t largest,
    const std::function<void(double)>& progress, std::stop_token stop);

// The warning to show before somebody sends a copy.
extern const char* const kCopyIsWholeCapture;

// The copy is still a normal .etl for any other tool, and the original is not modified. trace: what was read from
// `source`. After a failure or a stop, no file is left.
Result<CaptureCopy> saveWithNames(const std::filesystem::path& source, const Trace& trace, const std::filesystem::path& target,
    const CaptureCopyOptions& options, std::stop_token stop = {});
}

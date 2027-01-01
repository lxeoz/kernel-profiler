#pragma once
#include "analysis/moment.h"
#include "base/error.h"
#include "symbols/symbolizer.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>

// One small file about one slow frame, to attach to a bug report. This program only makes it: nothing is sent.
namespace kprof
{
struct DeveloperFileOptions
{
    uint32_t process = kNoIndex;                // in Trace::processes; kNoIndex = the one that looks like the game
    std::optional<uint64_t> swapChain;
    std::optional<uint32_t> frame;              // in Graphics::frames, of any program; without it, the worst slow frame
    std::optional<double> at;                   // seconds from the start of the capture: the slow frame nearest to it
    double around = 5;                          // seconds on each side of the frame
    SymbolOptions symbols;
    bool replace = false;                       // the user has agreed to replace the existing file
    std::function<void(double)> progress;       // 0 to 1
};

struct DeveloperFile
{
    std::filesystem::path file;
    uint64_t before = 0, trace = 0, bytes = 0;  // sizes of the whole capture, of the trace inside and of the file itself
    double seconds = 0, wholeSeconds = 0;       // lengths of the trace inside and of the whole capture
    double frameAt = 0, frameMs = 0;            // seconds from the start of the whole capture, and how long it took
    bool slow = false;
    size_t otherSlow = 0;                       // more slow frames inside
    uint32_t functions = 0, unnamed = 0;        // functions with a name, and modules without names
    uint64_t unreadable = 0;                    // damaged events that were left out
    std::string program;
    std::string explanation;                    // of the frame, according to the whole capture
    std::string pieceExplanation;               // the one that the file gives, only if it is different
};

// Texts for the window and the console: what the file holds, what was taken out and what is still there.
extern const char* const kDeveloperFileHolds;
extern const char* const kDeveloperFileLeavesOut;
extern const char* const kDeveloperFileStillSays;
std::string developerFileText(const DeveloperFile& file);       // describes the result in a few sentences

// "game-developer.zip" for "game.etl", or "game-developer.etl" if this Windows cannot make a zip.
std::wstring developerFileName(const std::filesystem::path& capture);

// target: a .zip gets the trace and a page with the results; an .etl, only the trace. trace: what was read from
// `source`, which is not touched. After a failure or a stop there is no file.
Result<DeveloperFile> saveForDeveloper(const std::filesystem::path& source, const Trace& trace, const std::filesystem::path& target,
    const DeveloperFileOptions& options, std::stop_token stop = {});
}

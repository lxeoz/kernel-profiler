#include "cli/pack_command.h"
#include "analysis/program_choice.h"
#include "base/text.h"
#include "session/capture_copy.h"
#include "session/developer_file.h"
#include "trace/trace_loader.h"

#include <cstdio>

namespace kprof::cli
{
namespace
{
Result<void> packMoment(const Options& options)
{
    const std::filesystem::path target = options.output.empty() ? std::filesystem::path(options.trace).replace_filename(developerFileName(options.trace)) : options.output;
    auto trace = loadTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    DeveloperFileOptions wanted{ .at = options.momentAt, .around = options.around };
    wanted.symbols = { options.symbolCache, !options.offline, [](const std::string& m) { fprintf(stderr, "%s\n", m.c_str()); }, options.symbolFolders };
    if (!options.process.empty())
    {
        const auto process = presentingProcess(*trace, options.process);
        if (!process) return std::unexpected(process.error());
        wanted.process = *process;
    }
    const auto made = saveForDeveloper(options.trace, *trace, target, wanted);
    if (!made) return std::unexpected(made.error());
    printf("%s\n\n%s\n%s\n", developerFileText(*made).c_str(), kDeveloperFileLeavesOut, kDeveloperFileStillSays);
    return {};
}
}

Result<void> pack(const Options& options)
{
    if (options.moment) return packMoment(options);
    std::filesystem::path target = options.output;
    if (target.empty()) target = std::filesystem::path(options.trace).replace_filename(options.trace.stem().wstring() + L"-names.etl");
    auto trace = loadTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());

    const SymbolOptions symbols{ options.symbolCache, !options.offline, [](const std::string& m) { fprintf(stderr, "%s\n", m.c_str()); }, options.symbolFolders };
    const auto copy = saveWithNames(options.trace, *trace, target, { .symbols = symbols });
    if (!copy) return std::unexpected(copy.error());
    constexpr double kMB = 1 << 20;
    printf("Saved: %s (%.1f MB, %.1f MB of them for the names of %u functions in %u files).\n", narrow(target.wstring()).c_str(), (double)copy->bytes / kMB,
        (double)copy->added / kMB, copy->functions, copy->modules);
    if (copy->unnamed) printf("%u more files have no names: they changed since the recording or are not on this PC.\n", copy->unnamed);
    printf("%s\nTo send one slow frame to the developer of the game, use --moment: it is far smaller and leaves those out.\n", kCopyIsWholeCapture);
    return {};
}
}

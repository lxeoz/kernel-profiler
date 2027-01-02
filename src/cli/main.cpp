#include "base/version.h"
#include "cli/capture_commands.h"
#include "cli/pack_command.h"
#include "cli/recording_service.h"
#include "cli/session_command.h"
#include "cli/trace_commands.h"

#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <exception>

using namespace kprof;
using namespace kprof::cli;

namespace
{
enum ExitCode { kOk = 0, kFailed = 1, kBadArguments = 2, kCutShort = 3 };

// SetConsoleOutputCP changes the whole console, not just this process.
struct Utf8Console
{
    UINT previous = GetConsoleOutputCP();
    Utf8Console() { SetConsoleOutputCP(CP_UTF8); }
    ~Utf8Console() { if (previous) SetConsoleOutputCP(previous); }
};

Result<ExitCode> recordAnd(Options options, Result<void> (*next)(const Options&))
{
    auto trace = chooseTrace(options);
    if (!trace) return std::unexpected(trace.error());
    options.trace = std::move(*trace);
    auto recorded = record(options);
    if (!recorded) return std::unexpected(recorded.error());
    if (next && !recorded->mustExit)
        if (auto done = next(options); !done) return std::unexpected(done.error());
    return recorded->cutShort ? kCutShort : kOk;
}

Result<ExitCode> execute(const Options& options)
{
    auto code = [](Result<void> done) { return done.transform([] { return kOk; }); };
    switch (options.command)
    {
    case Command::Help:    printf("%s", usageText()); return kOk;
    case Command::Version: printf("Kernel Profiler %s\n", kProgramVersion); return kOk;
    case Command::Run:     return recordAnd(options, report);
    case Command::Record:  return recordAnd(options, nullptr);
    case Command::Watch:   return code(watch(options));
    case Command::Report:  return code(report(options));
    case Command::Summary: return code(summary(options));
    case Command::Html:    return code(exportHtml(options));
    case Command::Frames:  return code(frames(options));
    case Command::Files:   return code(files(options));
    case Command::Events:  return code(events(options));
    case Command::Network: return code(network(options));
    case Command::Memory:  return code(memory(options));
    case Command::Code:    return code(showCode(options));
    case Command::Export:  return code(exportData(options));
    case Command::Diff:    return code(diff(options));
    case Command::Pack:    return code(pack(options));
    case Command::Session: return code(playSession(options));
    case Command::Counters: return code(listCounters());
    case Command::Stop:    return code(stopLeftBehind());
    case Command::Leftovers: return code(findLeftBehind());
    case Command::Serve:   return code(serve(options));
    }
    return kOk;
}

ExitCode run(int argc, wchar_t** argv)
{
    auto options = parseOptions({ argv + 1, (size_t)std::max(argc - 1, 0) });
    if (!options)
    {
        fprintf(stderr, "%s\n\n%s", options.error().message.c_str(), usageText());
        return kBadArguments;
    }
    Result<ExitCode> result = execute(*options);
    if (result) return *result;
    fprintf(stderr, "Error: %s\n", result.error().message.c_str());
    return kFailed;
}
}

int wmain(int argc, wchar_t** argv)
{
    // The imports already come from System32; this covers whatever is loaded from here on.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    Utf8Console console;
    // Uncaught, it would end the process without destroying anything, and a session left open
    // keeps recording.
    try { return run(argc, argv); }
    catch (const std::exception& e) { fprintf(stderr, "Error: %s\n", e.what()); }
    return kFailed;
}

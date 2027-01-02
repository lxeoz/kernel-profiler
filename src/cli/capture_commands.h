#pragma once
#include "cli/options.h"

// The commands that record, and the ones that clean up after a kprof that was killed.
namespace kprof::cli
{
struct Recorded
{
    bool cutShort = false;      // by the size limit or lack of disk space; the trace is valid
    bool mustExit = false;      // Windows is about to kill the process: no time for a report
};

// Where run and record write. An earlier recording is only replaced if that was asked for: a name that was given and is taken is
// an error, and without one the first free number is added to the usual name.
Result<std::filesystem::path> chooseTrace(const Options& options);
Result<Recorded> record(const Options& options);        // replaces the trace if it exists: see chooseTrace
Result<void> watch(const Options& options);
Result<void> listCounters();        // fails if this PC cannot record them
Result<void> stopLeftBehind();      // ends the recording that a killed kprof left. Fails if there is a live one
Result<void> findLeftBehind();      // only looks, without permissions; fails if there is nothing
}

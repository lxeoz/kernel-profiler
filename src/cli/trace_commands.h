#pragma once
#include "cli/options.h"

namespace kprof::cli
{
Result<void> report(const Options& options);
Result<void> summary(const Options& options);   // what stands out, in plain words
Result<void> frames(const Options& options);    // why each slow frame was late
Result<void> files(const Options& options);     // which files the disks were busy with
Result<void> events(const Options& options);    // what was marked, and which programs opened and closed
Result<void> network(const Options& options);   // how much each program sent and received
Result<void> memory(const Options& options);    // how much memory each program had
Result<void> showCode(const Options& options);  // the instructions and lines of a function
Result<void> exportData(const Options& options);        // call stacks, the results or the frames, for other programs
Result<void> diff(const Options& options);      // the CPU time of two captures, function by function
Result<void> exportHtml(const Options& options);    // one page with the results, to share
}

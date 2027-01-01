#pragma once
#include "base/error.h"
#include <filesystem>

namespace kprof
{
// Copies the events of `extra` to the end of `trace`. Both must have been recorded since the same boot
// of Windows, with the same buffer size. If `trace` was recorded into a file, the events of `extra`
// must come after its own. If anything fails, `trace` is left as it was.
Result<void> appendTrace(const std::filesystem::path& trace, const std::filesystem::path& extra);

// The time that a snapshot covers, from its first buffer to its last one; 0 if unknown. Its header only
// says when the recorder started.
double snapshotSeconds(const std::filesystem::path& trace);
}

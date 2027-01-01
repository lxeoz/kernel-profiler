#pragma once
#include <string>
#include <utility>
#include <vector>

namespace kprof
{
// PC settings that affect performance: (key, value) in UTF-8.
using Environment = std::vector<std::pair<std::string, std::string>>;

// Only reads settings, and needs no driver. A query that fails leaves its key out. Nothing here
// identifies the person or the PC, because captures get shared.
Environment queryEnvironment();

// One `key=value\n` line per entry, as it is stored in the capture.
std::string serializeEnvironment(const Environment& environment);
}

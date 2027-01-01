#pragma once
#include "base/error.h"

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace kprof
{
// Puts files of one folder in a new .zip, with the tar.exe included in Windows 10 and 11. names: file names, without folders.
// After a failure or a stop, no partial .zip is left.
Result<void> writeZip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::vector<std::wstring>& names, std::stop_token stop = {});
// Whether this Windows has what writeZip needs.
bool canZip();
}

#pragma once
#include "base/error.h"

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace kprof
{
// Puts files of one folder in a new .zip in that same folder, with the tar.exe included in Windows 10 and 11. The folder can have
// any name. zip and names are file names without folders, in ASCII: tar.exe loses whatever is not in the code page of the system.
// After a failure or a stop, no partial .zip is left.
Result<void> writeZip(const std::filesystem::path& folder, const std::wstring& zip, const std::vector<std::wstring>& names, std::stop_token stop = {});
// Whether this Windows has what writeZip needs.
bool canZip();
}

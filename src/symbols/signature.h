#pragma once
#include <filesystem>

namespace kprof
{
// Whether Microsoft signed the file, either in the file itself or in a Windows catalog, as with
// most system files. Never uses the network.
//
// Not enough to say that the file is Microsoft's own: it also signs other companies' drivers.
bool signedByMicrosoft(const std::filesystem::path& file);
}

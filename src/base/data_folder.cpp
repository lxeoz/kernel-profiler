#include "base/data_folder.h"

#include <windows.h>

namespace kprof
{
std::filesystem::path dataFolder()
{
    wchar_t local[MAX_PATH]{};
    DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    return (size && size < MAX_PATH ? std::filesystem::path(local) : std::filesystem::temp_directory_path()) / L"Kernel-Profiler";
}
}

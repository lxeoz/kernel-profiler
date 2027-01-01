#include "symbols/device_paths.h"
#include "base/text.h"

#include <windows.h>

namespace kprof
{
namespace
{
bool hasDriveLetter(std::wstring_view path)
{
    return path.size() >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))
        && path[1] == L':' && path[2] == L'\\';
}

// What follows `folder`, from the backslash on. The backslash is required because HarddiskVolume10
// is not inside HarddiskVolume1.
std::optional<std::wstring_view> afterFolder(std::wstring_view path, std::wstring_view folder)
{
    if (folder.empty() || !startsWithNoCase(path, folder) || path.size() == folder.size() || path[folder.size()] != L'\\') return {};
    return path.substr(folder.size());
}
}

DevicePaths::DevicePaths(std::wstring windowsDir, std::vector<Volume> volumes)
    : windowsDir_(std::move(windowsDir)), volumes_(std::move(volumes))
{
}

DevicePaths DevicePaths::fromSystem()
{
    wchar_t windowsDir[MAX_PATH]{};
    GetSystemWindowsDirectoryW(windowsDir, MAX_PATH);

    std::vector<Volume> volumes;
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter)
    {
        wchar_t drive[] = { letter, L':', 0 }, device[1024];
        if (QueryDosDeviceW(drive, device, 1024)) volumes.push_back({ device, drive });
    }
    return { windowsDir, std::move(volumes) };
}

std::optional<std::wstring> DevicePaths::toDos(std::wstring_view path) const
{
    if (auto rest = afterFolder(path, L"\\SystemRoot")) return windowsDir_ + std::wstring(*rest);
    // The paths of boot drivers have no volume: it is that of Windows.
    if (afterFolder(path, L"\\Windows")) return windowsDir_.substr(0, 2) + std::wstring(path);
    for (const auto& [device, drive] : volumes_)
        if (auto rest = afterFolder(path, device)) return drive + std::wstring(*rest);

    if (startsWithNoCase(path, L"\\??\\")) path.remove_prefix(4);
    if (hasDriveLetter(path)) return std::wstring(path);
    return {};
}
}

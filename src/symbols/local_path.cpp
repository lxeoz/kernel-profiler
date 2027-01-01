#include "symbols/local_path.h"
#include "base/text.h"

#include <windows.h>
#include <algorithm>
#include <cwchar>
#include <string>

namespace kprof
{
namespace
{
UINT driveType(std::wstring_view path)
{
    const wchar_t root[] = { path[0], L':', L'\\', 0 };
    return GetDriveTypeW(root);
}
}

bool isDeviceName(std::wstring_view name)
{
    std::wstring_view stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    const std::string text = narrow(stem);
    for (const char* device : { "con", "prn", "aux", "nul", "conin$", "conout$" })
        if (equalsNoCase(text, device)) return true;
    // Superscript digits count as well, and take two bytes in UTF-8.
    return text.size() >= 4 && text.size() <= 5 && (equalsNoCase(text.substr(0, 3), "com") || equalsNoCase(text.substr(0, 3), "lpt"))
        && (text.size() == 5 ? text[3] == '\xC2' : text[3] >= '0' && text[3] <= '9');
}

bool isPlainPath(std::wstring_view path)
{
    if (path.size() < 3 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) return false;
    if (!((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))) return false;
    for (size_t at = 3; at < path.size();)
    {
        const size_t end = std::min(path.find_first_of(L"\\/", at), path.size());
        const std::wstring_view part = path.substr(at, end - at);
        if (part == L"." || part == L".." || isDeviceName(part)) return false;
        if (std::ranges::any_of(part, [](wchar_t c) { return c < L' ' || wcschr(L":*?\"<>|;", c); })) return false;
        at = end + 1;
    }
    return true;
}

bool isLocalDiskPath(std::wstring_view path) { return isPlainPath(path) && driveType(path) == DRIVE_FIXED; }

FolderList splitFolders(std::wstring_view text)
{
    FolderList out;
    for (size_t at = 0; at <= text.size();)
    {
        const size_t end = std::min(text.find(L';', at), text.size());
        std::wstring_view part = text.substr(at, end - at);
        at = end + 1;
        while (!part.empty() && (part.front() == L' ' || part.front() == L'"')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == L' ' || part.back() == L'"')) part.remove_suffix(1);
        if (part.empty()) continue;
        if (isPlainPath(part) && driveType(part) != DRIVE_REMOTE)
        {
            if (auto folder = std::filesystem::path(part).make_preferred(); !std::ranges::contains(out.folders, folder)) out.folders.push_back(std::move(folder));
        }
        else out.rejected.emplace_back(part);
    }
    return out;
}
}

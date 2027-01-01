#include "base/identity.h"
#include "base/text.h"

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <algorithm>
#include <filesystem>

namespace kprof
{
std::vector<std::string> privateNames()
{
    std::vector<std::string> names;
    auto add = [&](std::wstring_view name) { if (!name.empty()) names.push_back(narrow(name)); };
    auto variable = [](const wchar_t* key) {
        wchar_t value[512]{};
        const DWORD size = GetEnvironmentVariableW(key, value, (DWORD)std::size(value));
        return size < std::size(value) ? std::wstring(value, size) : std::wstring();
    };
    add(variable(L"USERNAME"));
    // The folder keeps the original name of an account that was renamed.
    add(std::filesystem::path(variable(L"USERPROFILE")).filename().wstring());
    add(variable(L"USERDOMAIN"));
    for (COMPUTER_NAME_FORMAT format : { ComputerNameNetBIOS, ComputerNameDnsHostname, ComputerNameDnsDomain })
    {
        wchar_t name[256]{};
        DWORD size = (DWORD)std::size(name);
        if (GetComputerNameExW(format, name, &size)) add({ name, size });
    }
    return names;
}

std::vector<std::wstring> personalFolders()
{
    std::vector<std::wstring> folders;
    auto add = [&](std::wstring path) {
        while (!path.empty() && path.back() == L'\\') path.pop_back();
        if (path.empty() || std::ranges::contains(folders, path)) return;
        wchar_t device[MAX_PATH]{};
        if (path.size() == 2 && path[1] == L':' && QueryDosDeviceW(path.c_str(), device, (DWORD)std::size(device))) folders.push_back(device);
        folders.push_back(std::move(path));
    };
    for (const KNOWNFOLDERID& id : { FOLDERID_Documents, FOLDERID_Desktop, FOLDERID_Downloads, FOLDERID_Pictures, FOLDERID_Music, FOLDERID_Videos, FOLDERID_SkyDrive })
    {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path)) && path) add(path);
        CoTaskMemFree(path);
    }
    // A personal and a work OneDrive can coexist, and the call above returns only one.
    for (const wchar_t* key : { L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial" })
    {
        wchar_t value[1024]{};
        if (const DWORD size = GetEnvironmentVariableW(key, value, (DWORD)std::size(value)); size && size < std::size(value)) add({ value, size });
    }
    return folders;
}
}

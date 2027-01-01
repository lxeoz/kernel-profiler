#include "symbols/symbol_cache.h"
#include "base/text.h"
#include "base/unique_handle.h"
#include "symbols/symbol_server.h"

#include <functional>
#include <shared_mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
std::shared_mutex g_inUse;

// Opens a folder that is not a link. While it is open, neither it nor its parents can be renamed or replaced with a link.
UniqueHandle openFolder(const fs::path& path)
{
    UniqueHandle folder(CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!folder || !GetFileInformationByHandleEx(folder.get(), FileAttributeTagInfo, &info, sizeof(info))) return {};
    const bool real = (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    return real ? std::move(folder) : UniqueHandle();
}

std::vector<std::wstring> foldersIn(const fs::path& path)
{
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileExW((path / L"*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (search == INVALID_HANDLE_VALUE) return names;
    do
    {
        const std::wstring_view name = found.cFileName;
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && name != L"." && name != L"..") names.emplace_back(name);
    }
    while (FindNextFileW(search, &found));
    FindClose(search);
    return names;
}

// The size of a file that is not a link; empty if there is none.
std::optional<uint64_t> fileSize(const fs::path& path)
{
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return std::nullopt;
    return (uint64_t)info.nFileSizeHigh << 32 | info.nFileSizeLow;
}

using OnFile = std::function<void(const fs::path&, uint64_t)>;

// Calls `onFile` with every PDB of the cache, including incomplete downloads, and `onFolder` with each folder once it is closed.
void walk(const fs::path& cacheDir, const std::stop_token& stop, const OnFile& onFile, const std::function<void(const fs::path&)>& onFolder = {})
{
    const UniqueHandle root = openFolder(cacheDir);
    if (!root) return;
    for (const std::wstring& name : foldersIn(cacheDir))
    {
        if (stop.stop_requested()) return;
        const fs::path named = cacheDir / name;
        bool any = false;
        {
            const UniqueHandle folder = openFolder(named);
            if (!folder) continue;
            for (const std::wstring& id : foldersIn(named))
            {
                if (!isCachedPdbName(narrow(name), narrow(id))) continue;
                any = true;
                {
                    const UniqueHandle inner = openFolder(named / id);
                    if (!inner) continue;
                    for (const std::wstring& file : { name, name + kPartExtension })
                        if (const auto size = fileSize(named / id / file)) onFile(named / id / file, *size);
                }
                if (onFolder) onFolder(named / id);
            }
        }
        if (any && onFolder) onFolder(named);
    }
}

void count(SymbolCacheUse& use, uint64_t bytes) { use.bytes += bytes, ++use.files; }
}

SymbolCacheUse measureSymbolCache(const fs::path& cacheDir, std::stop_token stop)
{
    SymbolCacheUse use;
    walk(cacheDir, stop, [&](const fs::path&, uint64_t bytes) { count(use, bytes); });
    return use;
}

std::optional<EmptiedSymbolCache> emptySymbolCache(const fs::path& cacheDir)
{
    const std::unique_lock alone(g_inUse, std::try_to_lock);
    if (!alone) return std::nullopt;
    EmptiedSymbolCache result;
    walk(cacheDir, {},
        [&](const fs::path& file, uint64_t bytes) { count(DeleteFileW(file.c_str()) ? result.freed : result.kept, bytes); },
        [](const fs::path& folder) { RemoveDirectoryW(folder.c_str()); });     // fails if there is anything else in it
    return result;
}

SymbolCacheInUse::SymbolCacheInUse() { g_inUse.lock_shared(); }
SymbolCacheInUse::~SymbolCacheInUse() { g_inUse.unlock_shared(); }
}

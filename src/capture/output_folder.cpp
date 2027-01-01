#include "capture/output_folder.h"
#include "base/text.h"
#include "capture/capture_lock.h"
#include "capture/helper_file.h"

#include <algorithm>
#include <format>
#include <vector>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
constexpr size_t kIdentifier = 36;          // a GUID without braces
constexpr wchar_t kExtension[] = L".etl";

bool isCapture(const fs::path& file) { return equalsNoCase(narrow(file.extension().wstring()), ".etl"); }

bool isProofName(std::wstring_view name)
{
    if (name.size() != OutputFolder::kProofPrefix.size() + kIdentifier + OutputFolder::kProofSuffix.size()) return false;
    return name.starts_with(OutputFolder::kProofPrefix) && name.ends_with(OutputFolder::kProofSuffix)
        && std::ranges::all_of(name.substr(OutputFolder::kProofPrefix.size(), kIdentifier),
            [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F') || c == L'-'; });
}

std::wstring finalPath(HANDLE file)
{
    std::wstring path(1024, 0);
    DWORD size = GetFinalPathNameByHandleW(file, path.data(), (DWORD)path.size(), FILE_NAME_NORMALIZED);
    if (size >= path.size())
    {
        path.resize(size);
        size = GetFinalPathNameByHandleW(file, path.data(), (DWORD)path.size(), FILE_NAME_NORMALIZED);
    }
    if (!size || size >= path.size()) return {};
    path.resize(size);
    // ETW does not take the \\?\ prefix.
    constexpr std::wstring_view kLocal = L"\\\\?\\", kNetwork = L"\\\\?\\UNC\\";
    if (path.starts_with(kNetwork)) return L"\\\\" + path.substr(kNetwork.size());
    return path.starts_with(kLocal) ? path.substr(kLocal.size()) : path;
}
}

Result<OutputFolder> OutputFolder::open(const fs::path& folder, std::wstring_view proof)
{
    if (!folder.is_absolute() || !isProofName(proof)) return fail("The captures folder is not valid.");
    OutputFolder out;
    // Deletion is not shared, so neither this folder nor those above it can be renamed or removed.
    out.folder_ = UniqueHandle(CreateFileW(folder.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!out.folder_) return fail("Could not open the captures folder: " + describeWin32(GetLastError()));
    out.path_ = finalPath(out.folder_.get());
    if (out.path_.empty()) return fail("Could not open the captures folder: " + describeWin32(GetLastError()));

    const UniqueHandle shown(CreateFileW((out.path_ / proof).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!shown || !GetFileInformationByHandleEx(shown.get(), FileAttributeTagInfo, &info, sizeof(info)) || (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return fail("The captures folder does not belong to the program that wants to record.");

    // Only an empty folder can be turned into a link, so a file inside that nobody else can delete prevents
    // it. If the folder was swapped just before, the file is somewhere else: its final path tells.
    const fs::path anchor = out.path_ / (L"recorder-" + std::to_wstring(GetCurrentProcessId()) + std::wstring(kProofSuffix));
    out.anchor_ = UniqueHandle(CreateFileW(anchor.c_str(), GENERIC_READ | DELETE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!out.anchor_) return fail("Could not write in the captures folder: " + describeWin32(GetLastError()));
    if (!equalsNoCase(narrow(finalPath(out.anchor_.get())), narrow(anchor.wstring())))
        return fail("The captures folder changed while it was being opened.");
    out.removeLeftovers();
    return out;
}

Result<NewFile> OutputFolder::newCapture() const
{
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const std::wstring stem = std::format(L"{:04}-{:02}-{:02} {:02}.{:02}.{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    DWORD error = ERROR_FILE_EXISTS;
    for (int i = 1; i < 100 && error == ERROR_FILE_EXISTS; ++i)
    {
        auto file = NewFile::create(path_ / (stem + (i > 1 ? std::format(L" ({})", i) : L"") + kExtension));
        if (file) return std::move(*file);
        error = file.error();
    }
    return fail("Could not create the capture in " + narrow(path_.wstring()) + ": " + describeWin32(error));
}

// Deletes the helper files of captures that were being saved. Those in use cannot be deleted, so they stay.
void OutputFolder::removeLeftovers() const
{
    std::vector<fs::path> found;
    std::error_code error;
    for (fs::directory_iterator entry(path_, error), end; !error && entry != end; entry.increment(error))
        if (entry->path().stem().extension() == kExtension && entry->path().extension().native().starts_with(kInventoryExtension)) found.push_back(entry->path());
    for (const fs::path& file : found) DeleteFileW(file.c_str());
}

uint32_t OutputFolder::recoverCaptures() const
{
    CaptureLock lock;
    if (lock.acquire() != ERROR_SUCCESS) return 0;
    std::vector<fs::path> captures;
    std::error_code error;
    for (fs::directory_iterator entry(path_, error), end; !error && entry != end; entry.increment(error))
        if (isCapture(entry->path())) captures.push_back(entry->path());
    return (uint32_t)std::ranges::count_if(captures, NewFile::recover);
}

uint64_t OutputFolder::used() const
{
    uint64_t total = 0;
    std::error_code error;
    for (fs::directory_iterator entry(path_, error), end; !error && entry != end; entry.increment(error))
    {
        std::error_code ignored;
        if (isCapture(entry->path()) && entry->is_regular_file(ignored))
            if (const uint64_t size = entry->file_size(ignored); !ignored) total += size;
    }
    return total;
}
}

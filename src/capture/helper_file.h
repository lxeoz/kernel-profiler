#pragma once
#include "capture/new_file.h"

#include <windows.h>
#include <string>

namespace kprof
{
// Added to the name of a capture, for a file that only exists while the capture is being saved.
constexpr wchar_t kInventoryExtension[] = L".inventory";

// A file that is deleted with this object. If the name is taken it adds a number: the existing file may belong to somebody else,
// or to a capture that was killed.
struct HelperFile
{
    std::expected<NewFile, unsigned long> file;

    explicit HelperFile(const std::wstring& base) : file(firstFree(base)) {}
    HelperFile(const HelperFile&) = delete;
    HelperFile& operator=(const HelperFile&) = delete;
    ~HelperFile() { if (file) file->remove(); }

    static std::expected<NewFile, unsigned long> firstFree(const std::wstring& base)
    {
        for (int i = 1;; ++i)
        {
            auto created = NewFile::create(i == 1 ? base : base + std::to_wstring(i));
            if (created || created.error() != ERROR_FILE_EXISTS || i == 100) return created;
        }
    }
};
}

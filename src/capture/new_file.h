#pragma once
#include "base/unique_handle.h"
#include <expected>
#include <filesystem>

namespace kprof
{
// Creates an empty file for Windows to record into. ETW opens it by name with the permissions of this
// program, an administrator, while other users may be able to write in its folder. So until this object is
// destroyed only administrators can open the file, and nobody can put another one in its place. Then it
// gets the permissions of any other file in that folder.
class NewFile
{
public:
    // Never replaces a file or follows a link. The error is a Windows error code.
    static std::expected<NewFile, unsigned long> create(std::filesystem::path path);
    NewFile(NewFile&&) noexcept = default;
    NewFile& operator=(NewFile&&) = delete;
    ~NewFile();
    // For a file whose recorder was killed: gives it the permissions of its folder. Only if it has exactly those that create() sets,
    // nobody is writing it, and it is neither a link nor has other names. Hold the capture lock: the file of a running capture looks
    // the same.
    static bool recover(const std::filesystem::path& path);

    const std::filesystem::path& path() const { return path_; }
    void remove();                      // deletes the file

private:
    NewFile(std::filesystem::path path, UniqueHandle handle) : path_(std::move(path)), handle_(std::move(handle)) {}

    std::filesystem::path path_;
    UniqueHandle handle_;
};
}

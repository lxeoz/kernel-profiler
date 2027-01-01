#pragma once
#include "base/error.h"
#include "base/unique_handle.h"
#include "capture/new_file.h"
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace kprof
{
// The folder where the recorder, which runs as administrator, writes for a program that may not. That
// program must be able to write there too, and proves it by having a file in the folder while this opens
// it. From then on, nobody can swap the folder for a link to somewhere else.
class OutputFolder
{
public:
    // The proof is a file created by the other program. Its name is kProofPrefix, a unique identifier and
    // kProofSuffix, so that no file that was already there can pass for one.
    static constexpr std::wstring_view kProofPrefix = L"recording-", kProofSuffix = L".lock";
    static Result<OutputFolder> open(const std::filesystem::path& folder, std::wstring_view proof);

    const std::filesystem::path& path() const { return path_; }         // the real one, without links
    // An empty file for a capture, named after the current time.
    Result<NewFile> newCapture() const;
    uint64_t used() const;                  // bytes that the captures in it take up
    // A recorder that was killed leaves captures that only administrators can open: this gives them the permissions of the folder and
    // returns how many there were. It does nothing while another capture is running, because one of them may be its own.
    uint32_t recoverCaptures() const;

private:
    OutputFolder() = default;
    void removeLeftovers() const;           // helper files of a recorder that was killed
    std::filesystem::path path_;
    UniqueHandle folder_, anchor_;
};
}

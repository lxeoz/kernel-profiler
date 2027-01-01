#pragma once
#include "base/error.h"
#include "symbols/pe_image.h"

#include <windows.h>
#include <array>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

// Internal to symbols: checked access to an executable, which is untrusted data.
namespace kprof
{
struct PeHeaders
{
    uint32_t timeDateStamp = 0;
    uint32_t sizeOfImage = 0;
    uint16_t machine = 0;                   // IMAGE_FILE_MACHINE_*
    bool wide = false;                      // 64 bits
    std::array<IMAGE_DATA_DIRECTORY, IMAGE_NUMBEROF_DIRECTORY_ENTRIES> directories{};   // zero if not declared
};

// Reads by file offset or by RVA. Structures are copied out because those of a tampered file may not
// be aligned.
class PeReader
{
public:
    explicit PeReader(std::span<const std::byte> file) : file_(file) {}

    // To be called first: without the sections no RVA can be found.
    Result<void> readHeaders(PeHeaders& out);

    std::span<const std::byte> bytes(uint64_t offset, uint64_t size) const
    {
        if (offset > file_.size() || size > file_.size() - offset) return {};
        return file_.subspan((size_t)offset, (size_t)size);
    }

    template <class T> bool copy(uint64_t offset, T& out) const
    {
        auto source = bytes(offset, sizeof(T));
        if (source.empty()) return false;
        memcpy(&out, source.data(), sizeof(T));
        return true;
    }

    // Empty if the whole block does not fit in its section.
    std::span<const std::byte> bytesAtRva(uint32_t rva, uint32_t size) const;
    // From the RVA to the end of its section.
    std::span<const std::byte> restOfSection(uint32_t rva) const;
    // Empty if it is not printable or has no end.
    std::string_view nameAtRva(uint32_t rva) const;
    bool isCode(uint32_t rva) const;        // in a section that can be executed
    std::vector<CodeSection> codeSections() const;

    template <class T> bool copyAtRva(uint32_t rva, T& out) const
    {
        auto source = bytesAtRva(rva, sizeof(T));
        if (source.empty()) return false;
        memcpy(&out, source.data(), sizeof(T));
        return true;
    }

private:
    const IMAGE_SECTION_HEADER* sectionAt(uint32_t rva) const;

    std::span<const std::byte> file_;
    std::vector<IMAGE_SECTION_HEADER> sections_;
};

// Calls `use` with the contents of the file, which are only valid during the call. If the disk fails, the
// call is cut short and this returns an error.
Result<void> withMappedFile(const std::filesystem::path& path, const std::function<void(std::span<const std::byte>)>& use);
}

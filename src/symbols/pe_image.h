#pragma once
#include "base/error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace kprof
{
// A range of code from .pdata. The compiler may split a function into several of them.
struct FunctionRange
{
    uint32_t begin = 0, end = 0;    // RVAs, end not included
    uint32_t function = 0;          // start of the function that it belongs to
};

struct CodeSection { uint32_t begin = 0, end = 0; };

// What an executable says that helps to name its functions. The file is untrusted data: every read
// checks bounds, and a corrupt table is ignored without rejecting the rest.
struct PeImage
{
    uint32_t timeDateStamp = 0;
    uint32_t sizeOfImage = 0;
    uint16_t machine = 0;                   // IMAGE_FILE_MACHINE_*
    std::string pdbPath;                    // as the linker left it; not validated
    std::string pdbId;                      // GUID and age, as a symbol server expects them
    std::vector<FunctionRange> functions;   // sorted by begin
    std::vector<CodeSection> codeSections;  // those that can be executed

    std::string pdbName() const;            // file name only; not validated
    const FunctionRange* rangeAt(uint32_t rva) const;
    // Where the gap between functions that contains the RVA starts. Leaf functions are in the gaps,
    // because they need no entry in .pdata.
    uint32_t gapStart(uint32_t rva) const;
    // Start of the function containing the RVA, or the RVA itself if unknown.
    uint32_t functionStart(uint32_t rva) const;

    static Result<PeImage> parse(std::span<const std::byte> file);
    static Result<PeImage> read(const std::filesystem::path& path);
};
}

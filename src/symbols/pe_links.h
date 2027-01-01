#pragma once
#include "base/error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The names in an executable without symbols: the functions that it exports and those that it imports.
// The file is untrusted data: a corrupt table gives fewer names, never an error.
namespace kprof
{
struct ExportedFunction
{
    uint32_t rva = 0;
    std::string name;
};

struct ImportedFunction
{
    uint32_t slot = 0;              // RVA of the pointer that the calls go through
    std::string module, name;       // name: "#12" if it is imported by number
};

struct PeLinks
{
    std::vector<ExportedFunction> exports;  // by RVA, without those forwarded to another module
    std::vector<ImportedFunction> imports;  // by slot

    const ExportedFunction* exportAtOrBefore(uint32_t rva) const;
    const ExportedFunction* exportNamed(std::string_view name) const;
    const ImportedFunction* importAt(uint32_t slot) const;

    static Result<PeLinks> parse(std::span<const std::byte> file);
    static Result<PeLinks> read(const std::filesystem::path& path);
};
}

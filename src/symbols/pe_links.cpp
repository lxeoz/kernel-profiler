#include "symbols/pe_links.h"
#include "symbols/pe_reader.h"

#include <algorithm>

namespace kprof
{
namespace
{
// Far above any real binary; they only stop a tampered file from taking all the memory.
constexpr uint32_t kMaxExports = 1 << 18;
constexpr size_t kMaxImports = 1 << 18, kMaxImportedModules = 4096;

void readExports(const PeReader& file, const IMAGE_DATA_DIRECTORY& directory, std::vector<ExportedFunction>& out)
{
    IMAGE_EXPORT_DIRECTORY table;
    if (!directory.VirtualAddress || !file.copyAtRva(directory.VirtualAddress, table)) return;
    if (table.NumberOfNames > kMaxExports || table.NumberOfFunctions > kMaxExports) return;
    const auto functions = file.bytesAtRva(table.AddressOfFunctions, table.NumberOfFunctions * sizeof(DWORD));
    const auto names = file.bytesAtRva(table.AddressOfNames, table.NumberOfNames * sizeof(DWORD));
    const auto ordinals = file.bytesAtRva(table.AddressOfNameOrdinals, table.NumberOfNames * sizeof(WORD));
    if (functions.empty() || names.empty() || ordinals.empty()) return;

    for (uint32_t i = 0; i < table.NumberOfNames; ++i)
    {
        DWORD nameRva, rva;
        WORD index;
        memcpy(&nameRva, names.data() + i * sizeof(nameRva), sizeof(nameRva));
        memcpy(&index, ordinals.data() + i * sizeof(index), sizeof(index));
        if (index >= table.NumberOfFunctions) continue;
        memcpy(&rva, functions.data() + index * sizeof(rva), sizeof(rva));
        // An export whose address is inside this table is forwarded: it points to the name of the function in another module.
        if (!rva || rva - directory.VirtualAddress < directory.Size || !file.isCode(rva)) continue;
        if (auto name = file.nameAtRva(nameRva); !name.empty()) out.push_back({ rva, std::string(name) });
    }
    std::ranges::stable_sort(out, {}, &ExportedFunction::rva);
}

template <class Entry>
void readImportNames(const PeReader& file, std::string_view module, uint32_t names, uint32_t slots, size_t& left, std::vector<ImportedFunction>& out)
{
    constexpr Entry kByNumber = (Entry)1 << (sizeof(Entry) * 8 - 1);
    const auto entries = file.restOfSection(names);
    for (size_t at = 0; at + sizeof(Entry) <= entries.size() && left; at += sizeof(Entry), --left)
    {
        Entry entry;
        memcpy(&entry, entries.data() + at, sizeof(entry));
        if (!entry) return;
        const uint64_t slot = (uint64_t)slots + at;
        if (slot > UINT32_MAX) return;
        if (entry & kByNumber) out.push_back({ (uint32_t)slot, std::string(module), "#" + std::to_string(entry & 0xFFFF) });
        else if (entry < UINT32_MAX - sizeof(WORD))         // the name follows a two-byte hint
            if (auto name = file.nameAtRva((uint32_t)entry + sizeof(WORD)); !name.empty()) out.push_back({ (uint32_t)slot, std::string(module), std::string(name) });
    }
}

void readImports(const PeReader& file, const PeHeaders& headers, std::vector<ImportedFunction>& out)
{
    size_t left = kMaxImports;              // for all the modules together
    auto read = [&](uint32_t moduleName, uint32_t names, uint32_t slots) {
        const std::string_view module = file.nameAtRva(moduleName);
        if (module.empty() || !slots) return;
        if (headers.wide) readImportNames<uint64_t>(file, module, names ? names : slots, slots, left, out);
        else readImportNames<uint32_t>(file, module, names ? names : slots, slots, left, out);
    };
    uint64_t at = headers.directories[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    IMAGE_IMPORT_DESCRIPTOR module;
    for (size_t i = 0; at && i < kMaxImportedModules; ++i, at += sizeof(module))
    {
        if (at > UINT32_MAX || !file.copyAtRva((uint32_t)at, module) || !module.Name) break;
        read(module.Name, module.OriginalFirstThunk, module.FirstThunk);
    }
    at = headers.directories[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress;
    IMAGE_DELAYLOAD_DESCRIPTOR delayed;
    for (size_t i = 0; at && i < kMaxImportedModules; ++i, at += sizeof(delayed))
    {
        if (at > UINT32_MAX || !file.copyAtRva((uint32_t)at, delayed) || !delayed.DllNameRVA) break;
        // Very old linkers wrote absolute addresses instead of RVAs.
        if (delayed.Attributes.RvaBased) read(delayed.DllNameRVA, delayed.ImportNameTableRVA, delayed.ImportAddressTableRVA);
    }
    std::ranges::stable_sort(out, {}, &ImportedFunction::slot);
}
}

const ExportedFunction* PeLinks::exportAtOrBefore(uint32_t rva) const
{
    auto next = std::ranges::upper_bound(exports, rva, {}, &ExportedFunction::rva);
    if (next == exports.begin()) return nullptr;
    // Several names can share an address: always return the first one.
    return &*std::ranges::lower_bound(exports, std::prev(next)->rva, {}, &ExportedFunction::rva);
}

const ExportedFunction* PeLinks::exportNamed(std::string_view name) const
{
    auto found = std::ranges::find(exports, name, &ExportedFunction::name);
    return found == exports.end() ? nullptr : &*found;
}

const ImportedFunction* PeLinks::importAt(uint32_t slot) const
{
    auto found = std::ranges::lower_bound(imports, slot, {}, &ImportedFunction::slot);
    return found != imports.end() && found->slot == slot ? &*found : nullptr;
}

Result<PeLinks> PeLinks::parse(std::span<const std::byte> bytes)
{
    PeReader file(bytes);
    PeHeaders headers;
    if (auto read = file.readHeaders(headers); !read) return std::unexpected(read.error());
    PeLinks links;
    readExports(file, headers.directories[IMAGE_DIRECTORY_ENTRY_EXPORT], links.exports);
    readImports(file, headers, links.imports);
    return links;
}

Result<PeLinks> PeLinks::read(const std::filesystem::path& path)
{
    Result<PeLinks> links;
    if (auto read = withMappedFile(path, [&](std::span<const std::byte> bytes) { links = parse(bytes); }); !read) return std::unexpected(read.error());
    return links;
}
}

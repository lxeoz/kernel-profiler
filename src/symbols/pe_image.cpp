#include "symbols/pe_image.h"
#include "symbols/pe_reader.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>

namespace kprof
{
namespace
{
void readPdbReference(const PeReader& file, const IMAGE_DATA_DIRECTORY& directory, PeImage& image)
{
    constexpr size_t kNameOffset = 24;  // "RSDS", GUID and age
    auto table = file.bytesAtRva(directory.VirtualAddress, directory.Size);
    for (size_t at = 0; at + sizeof(IMAGE_DEBUG_DIRECTORY) <= table.size(); at += sizeof(IMAGE_DEBUG_DIRECTORY))
    {
        IMAGE_DEBUG_DIRECTORY entry;
        memcpy(&entry, table.data() + at, sizeof(entry));
        if (entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry.SizeOfData <= kNameOffset) continue;
        auto record = file.bytes(entry.PointerToRawData, entry.SizeOfData);
        if (record.empty() || memcmp(record.data(), "RSDS", 4) != 0) continue;

        GUID g;
        uint32_t age;
        memcpy(&g, record.data() + 4, sizeof(g));
        memcpy(&age, record.data() + 20, sizeof(age));
        auto* name = reinterpret_cast<const char*>(record.data()) + kNameOffset;
        image.pdbPath.assign(name, strnlen(name, record.size() - kNameOffset));

        char id[48];
        snprintf(id, sizeof(id), "%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%x", g.Data1, g.Data2, g.Data3,
            g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7], age);
        image.pdbId = id;
        return;
    }
}

// The entry of .pdata that this one continues, if any.
std::optional<IMAGE_RUNTIME_FUNCTION_ENTRY> parentOf(const PeReader& file, const IMAGE_RUNTIME_FUNCTION_ENTRY& entry)
{
    uint32_t parentRva = 0;
    if (entry.UnwindData & RUNTIME_FUNCTION_INDIRECT)
        parentRva = entry.UnwindData & ~(uint32_t)RUNTIME_FUNCTION_INDIRECT;
    else
    {
        // An UNWIND_INFO: version and flags, size of the prologue, count of codes, register. Then the codes,
        // of two bytes and always an even count, and the parent entry.
        uint8_t info[4];
        if (!file.copyAtRva(entry.UnwindData, info) || !((info[0] >> 3) & UNW_FLAG_CHAININFO)) return {};
        uint64_t rva = (uint64_t)entry.UnwindData + sizeof(info) + ((info[2] + 1u) & ~1u) * 2;
        if (rva > UINT32_MAX) return {};
        parentRva = (uint32_t)rva;
    }
    IMAGE_RUNTIME_FUNCTION_ENTRY parent;
    if (!file.copyAtRva(parentRva, parent)) return {};
    return parent;
}

void readFunctions(const PeReader& file, const IMAGE_DATA_DIRECTORY& directory, PeImage& image)
{
    constexpr int kMaxChain = 32;   // a tampered file can have cycles
    auto table = file.bytesAtRva(directory.VirtualAddress, directory.Size);
    image.functions.reserve(table.size() / sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY));
    for (size_t at = 0; at + sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY) <= table.size(); at += sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY))
    {
        IMAGE_RUNTIME_FUNCTION_ENTRY entry;
        memcpy(&entry, table.data() + at, sizeof(entry));
        if (!entry.BeginAddress || entry.EndAddress <= entry.BeginAddress || entry.EndAddress > image.sizeOfImage) continue;

        auto root = entry;
        int depth = 0;
        for (; depth < kMaxChain; ++depth)
        {
            auto parent = parentOf(file, root);
            if (!parent) break;
            root = *parent;
        }
        bool valid = depth < kMaxChain && root.BeginAddress && root.BeginAddress < image.sizeOfImage;
        image.functions.push_back({ entry.BeginAddress, entry.EndAddress, valid ? root.BeginAddress : entry.BeginAddress });
    }
    std::ranges::sort(image.functions, {}, &FunctionRange::begin);
}
}

std::string PeImage::pdbName() const
{
    size_t slash = pdbPath.find_last_of("\\/");
    return slash == std::string::npos ? pdbPath : pdbPath.substr(slash + 1);
}

const FunctionRange* PeImage::rangeAt(uint32_t rva) const
{
    auto it = std::ranges::upper_bound(functions, rva, {}, &FunctionRange::begin);
    if (it == functions.begin()) return nullptr;
    --it;
    return rva < it->end ? &*it : nullptr;
}

uint32_t PeImage::gapStart(uint32_t rva) const
{
    auto it = std::ranges::upper_bound(functions, rva, {}, &FunctionRange::begin);
    return it == functions.begin() ? 0 : std::prev(it)->end;
}

uint32_t PeImage::functionStart(uint32_t rva) const
{
    auto* range = rangeAt(rva);
    return range ? range->function : rva;
}

Result<PeImage> PeImage::parse(std::span<const std::byte> bytes)
{
    PeReader file(bytes);
    PeHeaders headers;
    if (auto read = file.readHeaders(headers); !read) return std::unexpected(read.error());

    PeImage image;
    image.timeDateStamp = headers.timeDateStamp;
    image.sizeOfImage = headers.sizeOfImage;
    image.machine = headers.machine;
    image.codeSections = file.codeSections();
    readPdbReference(file, headers.directories[IMAGE_DIRECTORY_ENTRY_DEBUG], image);
    // Other architectures use a different .pdata format.
    if (headers.machine == IMAGE_FILE_MACHINE_AMD64) readFunctions(file, headers.directories[IMAGE_DIRECTORY_ENTRY_EXCEPTION], image);
    return image;
}

Result<PeImage> PeImage::read(const std::filesystem::path& path)
{
    Result<PeImage> image;
    if (auto read = withMappedFile(path, [&](std::span<const std::byte> bytes) { image = parse(bytes); }); !read) return std::unexpected(read.error());
    return image;
}
}

#include "symbols/pe_reader.h"
#include "base/unique_handle.h"

#include <algorithm>
#include <memory>

namespace kprof
{
namespace
{
// The optional header is read up to its declared size, and the directories up to their
// declared count: both may be smaller than those of the full structure.
template <class Header>
bool readOptionalHeader(const PeReader& file, uint64_t offset, uint16_t declaredSize, PeHeaders& out)
{
    constexpr size_t fixedSize = offsetof(Header, DataDirectory);
    Header header{};
    auto source = file.bytes(offset, std::min<size_t>(declaredSize, sizeof(Header)));
    if (source.size() < fixedSize) return false;
    memcpy(&header, source.data(), source.size());
    out.sizeOfImage = header.SizeOfImage;

    size_t count = std::min<size_t>(header.NumberOfRvaAndSizes, (source.size() - fixedSize) / sizeof(IMAGE_DATA_DIRECTORY));
    std::copy_n(header.DataDirectory, std::min(count, out.directories.size()), out.directories.begin());
    return true;
}

// A file mapped in memory raises a structured exception if the disk fails or is removed while it is
// read. This is a function of its own because __try cannot be used where there are destructors.
bool useMapped(const std::function<void(std::span<const std::byte>)>& use, std::span<const std::byte> view)
{
    __try
    {
        use(view);
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}
}

Result<void> PeReader::readHeaders(PeHeaders& out)
{
    IMAGE_DOS_HEADER dos;
    if (!copy(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0) return fail("not an executable");

    uint64_t at = (uint64_t)dos.e_lfanew;
    DWORD signature;
    IMAGE_FILE_HEADER header;
    if (!copy(at, signature) || signature != IMAGE_NT_SIGNATURE) return fail("not a PE executable");
    at += sizeof(signature);
    if (!copy(at, header)) return fail("truncated PE header");
    at += sizeof(header);

    out.timeDateStamp = header.TimeDateStamp;
    out.machine = header.Machine;
    WORD magic;
    if (header.SizeOfOptionalHeader < sizeof(magic) || !copy(at, magic)) return fail("truncated PE header");
    out.wide = magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    bool ok = false;
    if (out.wide) ok = readOptionalHeader<IMAGE_OPTIONAL_HEADER64>(*this, at, header.SizeOfOptionalHeader, out);
    else if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) ok = readOptionalHeader<IMAGE_OPTIONAL_HEADER32>(*this, at, header.SizeOfOptionalHeader, out);
    if (!ok) return fail("invalid optional header");

    // Every lookup goes through all of them: with too many, a tampered file could hang the report.
    constexpr uint16_t kMaxSections = 256;
    if (header.NumberOfSections > kMaxSections) return fail("invalid section table");
    at += header.SizeOfOptionalHeader;
    sections_.resize(header.NumberOfSections);
    for (IMAGE_SECTION_HEADER& section : sections_)
    {
        if (!copy(at, section)) return fail("invalid section table");
        at += sizeof(section);
    }
    return {};
}

const IMAGE_SECTION_HEADER* PeReader::sectionAt(uint32_t rva) const
{
    auto found = std::ranges::find_if(sections_, [&](const IMAGE_SECTION_HEADER& s) { return rva >= s.VirtualAddress && rva - s.VirtualAddress < s.SizeOfRawData; });
    return found == sections_.end() ? nullptr : &*found;
}

std::span<const std::byte> PeReader::bytesAtRva(uint32_t rva, uint32_t size) const
{
    const IMAGE_SECTION_HEADER* s = sectionAt(rva);
    if (!s) return {};
    const uint32_t inside = rva - s->VirtualAddress;
    if (size > s->SizeOfRawData - inside) return {};
    return bytes((uint64_t)s->PointerToRawData + inside, size);
}

std::span<const std::byte> PeReader::restOfSection(uint32_t rva) const
{
    const IMAGE_SECTION_HEADER* s = sectionAt(rva);
    return s ? bytesAtRva(rva, s->SizeOfRawData - (rva - s->VirtualAddress)) : std::span<const std::byte>();
}

std::string_view PeReader::nameAtRva(uint32_t rva) const
{
    constexpr size_t kMaxName = 1024;
    auto rest = restOfSection(rva);
    std::string_view text(reinterpret_cast<const char*>(rest.data()), std::min(rest.size(), kMaxName));
    const size_t end = text.find('\0');
    if (end == std::string_view::npos) return {};
    text = text.substr(0, end);
    return std::ranges::all_of(text, [](char c) { return c > ' ' && c < 0x7F; }) ? text : std::string_view();
}

bool PeReader::isCode(uint32_t rva) const
{
    const IMAGE_SECTION_HEADER* s = sectionAt(rva);
    return s && (s->Characteristics & IMAGE_SCN_MEM_EXECUTE);
}

std::vector<CodeSection> PeReader::codeSections() const
{
    std::vector<CodeSection> out;
    for (const IMAGE_SECTION_HEADER& s : sections_)
        if ((s.Characteristics & IMAGE_SCN_MEM_EXECUTE) && s.SizeOfRawData <= UINT32_MAX - s.VirtualAddress) out.push_back({ s.VirtualAddress, s.VirtualAddress + s.SizeOfRawData });
    return out;
}

Result<void> withMappedFile(const std::filesystem::path& path, const std::function<void(std::span<const std::byte>)>& use)
{
    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file) return fail("could not open: " + describeWin32(GetLastError()));
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size)) return fail("could not read: " + describeWin32(GetLastError()));
    if (!size.QuadPart) return fail("empty file");
    UniqueHandle mapping(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
    if (!mapping) return fail("could not read: " + describeWin32(GetLastError()));
    std::unique_ptr<const void, decltype(&UnmapViewOfFile)> view(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0), &UnmapViewOfFile);
    if (!view) return fail("could not read: " + describeWin32(GetLastError()));
    if (!useMapped(use, { static_cast<const std::byte*>(view.get()), (size_t)size.QuadPart })) return fail("disk read error");
    return {};
}
}

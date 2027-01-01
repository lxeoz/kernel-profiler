#include "symbols/source_finder.h"
#include "base/text.h"
#include "base/unique_handle.h"
#include "symbols/local_path.h"

#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
constexpr LONGLONG kMaxFile = 16 << 20;
constexpr size_t kMaxLine = 2000, kMaxFolders = 64, kTabWidth = 4;

std::optional<std::string> readFile(const fs::path& path, bool chosenByUser)
{
    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    LARGE_INTEGER size{};
    if (!file || GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileSizeEx(file.get(), &size) || size.QuadPart > kMaxFile) return {};
    // A link on the disk can lead to the network.
    wchar_t real[1024];
    const DWORD length = GetFinalPathNameByHandleW(file.get(), real, (DWORD)std::size(real), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!chosenByUser && (!length || length >= std::size(real) || startsWithNoCase(real, L"\\\\?\\UNC\\"))) return {};

    std::string data((size_t)size.QuadPart, '\0');
    DWORD got = 0;
    if (!data.empty() && (!ReadFile(file.get(), data.data(), (DWORD)data.size(), &got, nullptr) || got != data.size())) return {};
    return data;
}

SourceText::Match compare(const SourceFile& file, const std::string& data)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    switch (file.kind)
    {
    case ChecksumKind::Md5: algorithm = BCRYPT_MD5_ALG_HANDLE; break;
    case ChecksumKind::Sha1: algorithm = BCRYPT_SHA1_ALG_HANDLE; break;
    case ChecksumKind::Sha256: algorithm = BCRYPT_SHA256_ALG_HANDLE; break;
    case ChecksumKind::None: return SourceText::Match::Unknown;
    }
    std::vector<uint8_t> hash(file.checksum.size());
    auto* bytes = reinterpret_cast<PUCHAR>(const_cast<char*>(data.data()));
    if (BCryptHash(algorithm, nullptr, 0, bytes, (ULONG)data.size(), hash.data(), (ULONG)hash.size()) != 0) return SourceText::Match::Unknown;
    return hash == file.checksum ? SourceText::Match::Same : SourceText::Match::Different;
}

std::string toUtf8(const std::string& data)
{
    if (data.starts_with("\xEF\xBB\xBF")) return data.substr(3);
    if (data.starts_with("\xFF\xFE"))
    {
        std::wstring wide((data.size() - 2) / 2, L'\0');
        memcpy(wide.data(), data.data() + 2, wide.size() * 2);
        return narrow(wide);
    }
    if (data.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(), (int)data.size(), nullptr, 0)) return data;
    // Old sources are in the code page of their author; that of this PC is the best guess.
    std::wstring wide((size_t)MultiByteToWideChar(CP_ACP, 0, data.data(), (int)data.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_ACP, 0, data.data(), (int)data.size(), wide.data(), (int)wide.size());
    return narrow(wide);
}

std::vector<std::string> splitLines(const std::string& text)
{
    std::vector<std::string> lines(1);
    size_t column = 0;
    for (char c : text)
    {
        std::string& line = lines.back();
        if (c == '\n')
        {
            lines.emplace_back();
            column = 0;
            continue;
        }
        if (c == '\r' || line.size() >= kMaxLine) continue;
        if (((unsigned char)c & 0xC0) != 0x80) ++column;
        if (c != '\t') { line += (unsigned char)c < 0x20 ? ' ' : c; continue; }
        const size_t spaces = kTabWidth - (column - 1) % kTabWidth;
        line.append(spaces, ' ');
        column += spaces - 1;
    }
    return lines;
}

// The last parts of the path, longest first: "game\src\ai.cpp", "src\ai.cpp", "ai.cpp".
std::vector<std::wstring> endings(std::wstring path)
{
    std::ranges::replace(path, L'/', L'\\');
    std::vector<std::wstring> out;
    for (size_t at = path.size() >= 2 && path[1] == L':' ? 2 : 0; at < path.size(); ++at)
        if ((at == 0 || path[at - 1] == L'\\') && path[at] != L'\\') out.push_back(path.substr(at));
    if (out.size() > kMaxFolders) out.erase(out.begin(), out.end() - kMaxFolders);
    return out;
}
}

Result<SourceText> readSource(const SourceFile& file, std::span<const fs::path> folders)
{
    std::optional<SourceText> best;
    auto consider = [&](const fs::path& path, bool chosenByUser) {
        if (best && best->match == SourceText::Match::Same) return;
        auto data = readFile(path, chosenByUser);
        if (!data) return;
        const SourceText::Match match = compare(file, *data);
        if (!best || match == SourceText::Match::Same) best = SourceText{ path.wstring(), splitLines(toUtf8(*data)), match };
    };
    const std::wstring original = widen(file.path);
    if (isLocalDiskPath(original)) consider(fs::path(original).make_preferred(), false);
    const std::vector<std::wstring> ends = endings(original);
    for (const fs::path& folder : folders)
        for (const std::wstring& end : ends)
            if (const fs::path path = folder / end; isPlainPath(path.wstring())) consider(path, true);
    if (best) return std::move(*best);
    return fail("The source file is not on this PC.");
}
}

#include "trace/private_text.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <string_view>

namespace kprof
{
namespace
{
constexpr wchar_t kCover = L'x';
constexpr std::wstring_view kHomes[] = { L"Users", L"Documents and Settings" };
constexpr std::wstring_view kNobodys[] = { L"Public", L"Default", L"Default User", L"All Users" };
constexpr std::wstring_view kPersonal[] = { L"Documents", L"My Documents", L"Desktop", L"Downloads", L"Pictures", L"Music", L"Videos" };
constexpr std::wstring_view kOfGames[] = { L"My Games", L"Saved Games" };
constexpr std::wstring_view kCloud = L"OneDrive";
// Extensions that are left uncovered. Whatever follows the last dot in any other name may be part of the name itself.
constexpr std::wstring_view kExtensions[] = { L"7z", L"asset", L"avi", L"bak", L"bat", L"bik", L"bin", L"blk", L"bmp", L"bnk", L"cache", L"cfg", L"csv", L"dat", L"db", L"dds", L"dll", L"doc", L"docx",
    L"etl", L"exe", L"gif", L"htm", L"html", L"ico", L"ini", L"iso", L"jpeg", L"jpg", L"js", L"json", L"lnk", L"lock", L"log", L"lua", L"mkv", L"mov", L"mp3", L"mp4", L"msi", L"ogg", L"pak", L"pck",
    L"pdf", L"png", L"ps1", L"psd", L"py", L"rar", L"rpf", L"sav", L"save", L"sys", L"tmp", L"ttf", L"txt", L"ucas", L"url", L"utoc", L"vdf", L"vpk", L"wad", L"wav", L"webm", L"webp", L"wem", L"xls",
    L"xlsx", L"xml", L"yaml", L"yml", L"zip" };
constexpr size_t kLeastWord = 3;                    // letters of a word to look for it inside a name: shorter ones are everywhere
constexpr size_t kLeastAlone = 5;                   // letters of a word to trust it among bytes: shorter ones turn up by chance
// How the identifiers of the accounts of people begin: local or domain ones, and those of Microsoft Entra. The accounts of Windows
// itself are the same on every PC.
constexpr std::string_view kAccounts[] = { "S-1-5-21-", "S-1-12-1-" };

bool equal(std::wstring_view a, std::wstring_view b) { return a.size() == b.size() && CompareStringOrdinal(a.data(), (int)a.size(), b.data(), (int)b.size(), TRUE) == CSTR_EQUAL; }
bool isAny(std::wstring_view text, std::span<const std::wstring_view> of) { return std::ranges::any_of(of, [&](std::wstring_view one) { return equal(text, one); }); }
bool isSlash(wchar_t c) { return c == L'\\' || c == L'/'; }
bool isCovered(std::wstring_view text) { return std::ranges::all_of(text, [](wchar_t c) { return c == kCover; }); }

struct Part
{
    size_t from = 0, to = 0;
    std::wstring_view of(std::wstring_view text) const { return text.substr(from, to - from); }
};

std::vector<Part> partsOf(std::wstring_view text)
{
    std::vector<Part> parts;
    for (size_t from = 0; from <= text.size();)
    {
        const size_t to = std::min(text.find_first_of(L"\\/", from), text.size());
        parts.push_back({ from, to });
        from = to + 1;
    }
    return parts;
}

// Also matches the short name that Windows gives to old programs: DOCUME~1.
bool isNamed(std::wstring_view part, std::wstring_view name)
{
    if (equal(part, name)) return true;
    constexpr size_t kLeft = 6;
    const size_t mark = part.find(L'~');
    if (mark == std::wstring_view::npos || mark + 1 == part.size() || !std::ranges::all_of(part.substr(mark + 1), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) return false;
    std::wstring whole(name);
    std::erase(whole, L' ');
    return whole.size() > kLeft && equal(part.substr(0, mark), std::wstring_view(whole).substr(0, kLeft));
}
bool isPersonal(std::wstring_view part) { return std::ranges::any_of(kPersonal, [&](std::wstring_view name) { return isNamed(part, name); }); }
bool isCloud(std::wstring_view part) { return equal(part.substr(0, kCloud.size()), kCloud) || isNamed(part, kCloud); }

// Index of the first part that is a folder, after the volume: C:, \??\C:, \\?\C:, \Device\HarddiskVolume3. A server counts as a folder.
size_t firstFolder(std::wstring_view text, const std::vector<Part>& parts)
{
    size_t at = 0;
    while (at < parts.size() && (parts[at].from == parts[at].to || equal(parts[at].of(text), L"?") || equal(parts[at].of(text), L"??") || equal(parts[at].of(text), L"."))) ++at;
    if (at + 1 < parts.size() && equal(parts[at].of(text), L"Device")) return at + 2;
    return at < parts.size() && parts[at].of(text).ends_with(L':') ? at + 1 : at;
}

void coverPart(std::wstring& text, size_t from, size_t to) { std::fill(text.begin() + (ptrdiff_t)from, text.begin() + (ptrdiff_t)to, kCover); }

// Leaves a known extension: it tells what kind of file it was.
void coverName(std::wstring& text, Part part)
{
    const size_t dot = part.of(text).rfind(L'.');
    coverPart(text, part.from, dot != std::wstring_view::npos && isAny(part.of(text).substr(dot + 1), kExtensions) ? part.from + dot : part.to);
}

void coverWord(std::wstring& text, Part part, std::wstring_view word)
{
    if (word.empty() || part.to - part.from < word.size()) return;
    const auto letter = [&](size_t i) { return iswalnum(text[i]) != 0; };
    for (size_t i = part.from; i + word.size() <= part.to; ++i)
    {
        const size_t end = i + word.size();
        const bool whole = i == part.from && end == part.to;
        if (!whole && (word.size() < kLeastWord || (i > part.from && letter(i - 1)) || (end < part.to && letter(end)))) continue;
        if (equal(std::wstring_view(text).substr(i, word.size()), word)) coverPart(text, i, end), i = end - 1;
    }
}

bool isDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
wchar_t upper(wchar_t c) { return c >= L'a' && c <= L'z' ? (wchar_t)(c - L'a' + L'A') : c; }

void coverAccounts(std::wstring& text)
{
    for (size_t i = 0; i < text.size(); ++i)
        for (std::string_view account : kAccounts)
        {
            size_t end = i + account.size();
            if (end >= text.size() || !isDigit(text[end]) || !std::ranges::equal(account, std::wstring_view(text).substr(i, account.size()), {}, [](char c) { return (wchar_t)c; }, upper)) continue;
            while (end < text.size() && (isDigit(text[end]) || text[end] == L'-')) ++end;
            coverPart(text, i, end);
            i = end - 1;
            break;
        }
}

wchar_t letterAt(std::span<const uint8_t> bytes, size_t at, size_t step) { return step == 1 ? (wchar_t)bytes[at] : (wchar_t)(bytes[at] | bytes[at + 1] << 8); }

bool isAccountAt(std::span<const uint8_t> bytes, size_t at, size_t step)
{
    return std::ranges::any_of(kAccounts, [&](std::string_view account) {
        if (bytes.size() - at < (account.size() + 1) * step) return false;
        for (size_t i = 0; i < account.size(); ++i)
            if (upper(letterAt(bytes, at + i * step, step)) != (wchar_t)account[i]) return false;
        return isDigit(letterAt(bytes, at + account.size() * step, step));
    });
}

bool endsName(wchar_t c) { return c < 0x20 || isSlash(c) || std::wstring_view(L"\"<>|*?:").contains(c); }

// Whether what comes before a slash looks like the end of a path: another slash, a drive, or a name of at least three letters.
bool followsPath(std::span<const uint8_t> bytes, size_t slash, size_t step)
{
    auto before = [&](size_t n) { return slash >= n * step ? letterAt(bytes, slash - n * step, step) : L'\0'; };
    if (isSlash(before(1)) || (before(1) == L':' && iswalpha(before(2)))) return true;
    for (size_t n = 1; n <= 3; ++n)
        if (endsName(before(n)) || before(n) > 0x24F) return false;
    return true;
}

// Reads the name that starts at `at`, of `step` bytes per character, up to a slash or any character that a name cannot have.
std::wstring nameAt(std::span<const uint8_t> bytes, size_t at, size_t step, bool& ends)
{
    constexpr size_t kLongest = 256;
    std::wstring name;
    ends = true;
    for (; at + step <= bytes.size() && name.size() < kLongest; at += step)
    {
        const wchar_t c = letterAt(bytes, at, step);
        if (endsName(c)) return name;
        name += c;
    }
    ends = false;
    return name;
}
}

PrivateText::PrivateText(std::vector<std::wstring> words, std::wstring ownFolder, std::vector<std::wstring> personal) : words_(std::move(words)), ownFolder_(std::move(ownFolder))
{
    std::erase_if(words_, [](const std::wstring& word) { return word.empty() || isAny(word, kNobodys); });
    // Longest first: a word that is part of another must not leave the rest of it uncovered.
    std::ranges::stable_sort(words_, std::ranges::greater{}, &std::wstring::size);
    for (const std::wstring& path : personal)
    {
        const std::vector<Part> parts = partsOf(path);
        const size_t first = firstFolder(path, parts);
        Place place;
        for (size_t i = first; i < parts.size(); ++i)
            if (parts[i].from != parts[i].to) place.folders.emplace_back(parts[i].of(path));
        if (place.folders.empty() && first) place.volume = path.substr(0, parts[first - 1].to);
        if (!place.folders.empty() || !place.volume.empty()) personal_.push_back(std::move(place));
    }
}

void PrivateText::cover(std::wstring& text, bool keepName) const
{
    const std::vector<Part> parts = partsOf(text);
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const bool name = i + 1 == parts.size();
        if (i && isAny(parts[i - 1].of(text), kHomes))
        {
            if (!isAny(parts[i].of(text), kNobodys)) coverPart(text, parts[i].from, parts[i].to);
        }
        else if (!name || !keepName)
            for (const std::wstring& word : words_) coverWord(text, parts[i], word);
    }
    coverAccounts(text);
}

bool PrivateText::isOwn(const std::wstring& path) const
{
    return !ownFolder_.empty() && path.size() > ownFolder_.size() && isSlash(path[ownFolder_.size()]) && equal(std::wstring_view(path).substr(0, ownFolder_.size()), ownFolder_);
}

void PrivateText::coverFile(std::wstring& path, bool keepName) const
{
    const std::vector<Part> parts = partsOf(path);
    const size_t first = firstFolder(path, parts);
    // Number of parts before the personal content, and the deepest place where it could begin.
    size_t inside = 0, deepest = 0;
    const auto place = [&](size_t end) {
        inside = inside ? std::min(inside, end) : end;
        deepest = std::max(deepest, end);
    };
    const auto look = [&](size_t folder) {
        if (folder >= parts.size()) return;
        if (isPersonal(parts[folder].of(path))) place(folder + 1);
        if (!isCloud(parts[folder].of(path))) return;
        place(folder + 1);
        deepest = std::max(deepest, folder + 2);        // the desktop is one level below, and its name depends on the language
    };
    look(first);                                        // D:\Documents, whoever it belongs to
    size_t home = std::max<size_t>(first, 1);
    while (home < parts.size() && !isAny(parts[home].of(path), kHomes)) ++home;
    look(home + 2);                                     // C:\Users\name\Documents
    for (const Place& known : personal_)
    {
        const size_t end = first + known.folders.size();
        if (end > parts.size() || (known.folders.empty() && (!first || !equal(std::wstring_view(path).substr(0, parts[first - 1].to), known.volume)))) continue;
        if (std::ranges::equal(known.folders, std::span(parts).subspan(first, known.folders.size()), [&](const std::wstring& name, Part part) { return equal(name, part.of(path)); })) place(end);
    }
    while (inside && inside < parts.size() && isPersonal(parts[inside].of(path))) ++inside;
    deepest = std::max(deepest, inside);

    // A program that is directly in Downloads, or in the root of a drive, does not make everything there its own.
    const bool own = isOwn(path) && partsOf(ownFolder_).size() > deepest;
    if (inside && inside < parts.size() && !own && !isAny(parts[inside].of(path), kOfGames))
        for (size_t i = inside; i < parts.size(); ++i)
        {
            if (i + 1 < parts.size()) coverPart(path, parts[i].from, parts[i].to);
            else if (!keepName) coverName(path, parts[i]);
        }
    // The name of the company in "OneDrive - Company".
    for (size_t folder : { first, home + 2 })
        if (folder + 1 < parts.size() && equal(parts[folder].of(path).substr(0, kCloud.size()), kCloud)) coverPart(path, parts[folder].from + kCloud.size(), parts[folder].to);
    cover(path, keepName);
}

bool PrivateText::remains(std::span<const uint8_t> bytes) const
{
    // The same as kAccounts, in binary.
    constexpr std::array<uint8_t, 12> kBinary[] = { { 1, 5, 0, 0, 0, 0, 0, 5, 21, 0, 0, 0 }, { 1, 5, 0, 0, 0, 0, 0, 12, 1, 0, 0, 0 } };
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        const uint8_t c = bytes[i];
        if (c == 1 && bytes.size() - i >= 12 && std::ranges::any_of(kBinary, [&](const auto& account) { return !memcmp(bytes.data() + i, account.data(), account.size()); })) return true;
        if ((c == 'S' || c == 's') && (isAccountAt(bytes, i, 1) || isAccountAt(bytes, i, 2))) return true;
        if (c != '\\' && c != '/') continue;
        for (size_t step : { size_t{ 1 }, size_t{ 2 } })
        {
            if (step == 2 && (i + 1 >= bytes.size() || bytes[i + 1])) continue;
            bool ends = false;
            const std::wstring name = nameAt(bytes, i + step, step, ends);
            if (name.empty()) continue;
            const bool enough = name.size() >= kLeastAlone || (name.size() >= kLeastWord && followsPath(bytes, i, step));
            if (enough && std::ranges::any_of(words_, [&](const std::wstring& word) { return equal(word, name); }) && !isCovered(name)) return true;
            const size_t next = i + step + name.size() * step;
            if (!isAny(name, kHomes) || next + step > bytes.size() || !isSlash((wchar_t)bytes[next])) continue;
            const std::wstring user = nameAt(bytes, next + step, step, ends);
            if (!user.empty() && !isCovered(user) && !isAny(user, kNobodys)) return true;
        }
    }
    return false;
}
}

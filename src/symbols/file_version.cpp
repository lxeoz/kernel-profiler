#include "symbols/file_version.h"
#include "base/text.h"

#include <windows.h>
#include <algorithm>
#include <cwchar>
#include <optional>
#include <vector>

namespace kprof
{
namespace
{
// Gives `accept` the text in each of its languages, until it returns true.
template <class Accept> bool findText(std::vector<BYTE>& data, const wchar_t* name, Accept accept)
{
    struct Translation { WORD language, codePage; }* list = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&list, &bytes)) return false;
    for (UINT i = 0; i < bytes / sizeof(Translation); ++i)
    {
        wchar_t key[96];
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\%s", list[i].language, list[i].codePage, name);
        wchar_t* text = nullptr;
        UINT chars = 0;
        if (!VerQueryValueW(data.data(), key, (void**)&text, &chars) || !text) continue;
        if (accept(std::wstring_view(text, wcsnlen(text, chars)))) return true;
    }
    return false;
}

std::vector<BYTE> versionData(const std::filesystem::path& file)
{
    DWORD ignored = 0, size = GetFileVersionInfoSizeW(file.c_str(), &ignored);
    std::vector<BYTE> data(size);
    if (size && !GetFileVersionInfoW(file.c_str(), 0, size, data.data())) data.clear();
    return data;
}

std::string readText(std::vector<BYTE>& data, const wchar_t* name)
{
    constexpr size_t kMaxText = 100;
    std::string out;
    findText(data, name, [&](std::wstring_view text) {
        out = narrow(text.substr(0, kMaxText));
        std::ranges::replace_if(out, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return !out.empty();
    });
    return out;
}
}

std::string fileDescription(const std::filesystem::path& file)
{
    std::vector<BYTE> data = versionData(file);
    if (data.empty()) return {};
    std::string text = readText(data, L"FileDescription");
    if (text.empty()) text = readText(data, L"ProductName");
    const std::string version = readText(data, L"FileVersion");
    if (text.empty() || version.empty()) return text;
    return text + ", version " + version;
}

bool claimsToBeMicrosofts(const std::filesystem::path& file)
{
    std::vector<BYTE> data = versionData(file);
    if (data.empty()) return false;
    return findText(data, L"CompanyName", [](std::wstring_view company) {
        // At the start and as a whole word: "Plugins for Microsoft Office" is third-party.
        constexpr std::wstring_view kCompany = L"Microsoft";
        return startsWithNoCase(company, kCompany)
            && (company.size() == kCompany.size() || wcschr(L" (\u00AE", company[kCompany.size()]));
    });
}
}

#include "symbols/image_description.h"
#include "base/text.h"
#include "symbols/device_paths.h"
#include "symbols/pe_image.h"

#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace kprof
{
namespace
{
constexpr size_t kMaxText = 120;

std::string versionText(std::vector<std::byte>& resource, const wchar_t* name)
{
    struct Language { WORD language, codePage; };
    Language* languages = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(resource.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&languages), &bytes) || bytes < sizeof(Language)) return {};
    wchar_t key[80];
    swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\%s", languages->language, languages->codePage, name);
    const wchar_t* text = nullptr;
    UINT length = 0;                            // in characters, including the final zero
    if (!VerQueryValueW(resource.data(), key, reinterpret_cast<void**>(const_cast<wchar_t**>(&text)), &length) || !length) return {};
    std::string value = narrow({ text, wcsnlen(text, std::min<size_t>(length, kMaxText)) });
    std::ranges::replace_if(value, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');
    value.erase(0, value.find_first_not_of(' '));
    value.erase(value.find_last_not_of(' ') + 1);
    return value;
}
}

std::string describeImage(const Module& module)
{
    const auto path = DevicePaths::fromSystem().toDos(module.path);
    if (!path) return {};
    auto image = PeImage::read(*path);
    if (!image || image->sizeOfImage != module.size || (module.timeDateStamp && image->timeDateStamp != module.timeDateStamp)) return {};

    const DWORD size = GetFileVersionInfoSizeW(path->c_str(), nullptr);
    std::vector<std::byte> resource(size);
    if (!size || !GetFileVersionInfoW(path->c_str(), 0, size, resource.data())) return {};
    std::string description = versionText(resource, L"FileDescription"), company = versionText(resource, L"CompanyName");
    if (description.empty() || company.empty()) return description + company;
    return description + ", " + company;
}
}

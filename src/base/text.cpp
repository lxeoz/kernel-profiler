#include "base/text.h"

#include <windows.h>
#include <algorithm>

namespace kprof
{
std::string narrow(std::wstring_view text)
{
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring widen(std::string_view text)
{
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size);
    return out;
}

namespace
{
std::string mapCase(std::string_view text, DWORD how)
{
    std::wstring wide = widen(text);
    if (!wide.empty()) LCMapStringEx(LOCALE_NAME_INVARIANT, how, wide.data(), (int)wide.size(), wide.data(), (int)wide.size(), nullptr, nullptr, 0);
    return narrow(wide);
}
}

std::string upperCase(std::string_view text) { return mapCase(text, LCMAP_UPPERCASE); }
std::string lowerCase(std::string_view text) { return mapCase(text, LCMAP_LOWERCASE); }

std::wstring fileNameOf(std::wstring_view path)
{
    size_t slash = path.find_last_of(L"\\/");
    return std::wstring(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
}

bool startsWithNoCase(std::wstring_view text, std::wstring_view prefix)
{
    return text.size() >= prefix.size() && _wcsnicmp(text.data(), prefix.data(), prefix.size()) == 0;
}

bool equalsNoCase(std::string_view a, std::string_view b)
{
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    return std::ranges::equal(a, b, {}, lower, lower);
}
}

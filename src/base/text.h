#pragma once
#include <string>
#include <string_view>

namespace kprof
{
std::string narrow(std::wstring_view text);     // UTF-16 -> UTF-8
std::wstring widen(std::string_view text);      // UTF-8 -> UTF-16
std::wstring fileNameOf(std::wstring_view path);
bool startsWithNoCase(std::wstring_view text, std::wstring_view prefix);
// In any alphabet, with the same result in every language of Windows.
std::string upperCase(std::string_view text);
std::string lowerCase(std::string_view text);
bool equalsNoCase(std::string_view a, std::string_view b);   // ASCII only
}

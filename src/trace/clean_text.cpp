#include "trace/clean_text.h"
#include "base/text.h"

#include <algorithm>
#include <cstdint>

namespace kprof
{
namespace
{
bool isUnprintable(wchar_t c)
{
    return c < 0x20 || (c >= 0x7F && c < 0xA0)          // control
        || c == 0x2028 || c == 0x2029                   // Unicode line breaks
        || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);    // change the order of the text
}
}

std::string cleanText(std::string_view text, size_t limit)
{
    // Fast path: almost every text is plain ASCII.
    if (text.size() <= limit && std::ranges::all_of(text, [](char c) { return c > 0x20 && c < 0x7F; })) return std::string(text);
    if (text.size() > limit)
    {
        // Do not split a character: bytes 10xxxxxx continue the previous one.
        while (limit > 0 && ((uint8_t)text[limit] & 0xC0) == 0x80) --limit;
        text = text.substr(0, limit);
    }
    // The round trip replaces bytes that are not valid UTF-8.
    std::wstring wide = widen(text);
    std::ranges::replace_if(wide, isUnprintable, L' ');
    size_t first = wide.find_first_not_of(L' ');
    if (first == std::wstring::npos) return {};
    return narrow(std::wstring_view(wide).substr(first, wide.find_last_not_of(L' ') - first + 1));
}
}

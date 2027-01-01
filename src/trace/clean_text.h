#pragma once
#include <string>
#include <string_view>

namespace kprof
{
// Makes text from a file safe to show: at most `limit` bytes of valid UTF-8, without control characters or
// characters that reorder the text, and trimmed.
std::string cleanText(std::string_view text, size_t limit);
}

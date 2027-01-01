#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace kprof::cli
{
// For every text that comes from a capture, where any program can choose the names: an escape
// sequence must not reach the console, nor a line break the middle of a table or a CSV.
inline std::string printable(std::string text)
{
    std::ranges::replace_if(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, '?');
    return text;
}

// A field of a CSV. A spreadsheet would run anything that starts with = + - @ as a formula.
inline std::string quoted(std::string text)
{
    text = printable(std::move(text));
    if (!text.empty() && std::string_view("=+-@").contains(text[0])) text.insert(0, "'");
    for (size_t at = 0; (at = text.find('"', at)) != std::string::npos; at += 2) text.insert(at, "\"");
    return "\"" + text + "\"";
}
}

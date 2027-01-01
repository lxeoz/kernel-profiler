#include "base/json.h"

#include <cmath>
#include <format>

namespace kprof
{
namespace
{
constexpr uint32_t kInvalid = 0xFFFFFFFF;

// The first character of a UTF-8 text and its length in bytes. Overlong forms and UTF-16 surrogates are invalid.
struct Decoded { uint32_t character = kInvalid; size_t bytes = 1; };
Decoded decode(std::string_view text)
{
    const auto byte = [&](size_t i) { return i < text.size() ? (unsigned char)text[i] : 0u; };
    const uint32_t first = byte(0);
    if (first < 0x80) return { first };
    const size_t length = first >= 0xC2 && first <= 0xDF ? 2 : first >= 0xE0 && first <= 0xEF ? 3 : first >= 0xF0 && first <= 0xF4 ? 4 : 0;
    if (!length) return {};
    uint32_t character = first & (0xFFu >> (length + 1));
    for (size_t i = 1; i < length; ++i)
    {
        if ((byte(i) & 0xC0) != 0x80) return { kInvalid, i };
        character = character << 6 | (byte(i) & 0x3F);
    }
    const bool overlong = (length == 3 && character < 0x800) || (length == 4 && character < 0x10000);
    if (overlong || character > 0x10FFFF || (character >= 0xD800 && character <= 0xDFFF)) return { kInvalid, length };
    return { character, length };
}

// Control characters, zero-width spaces, direction marks, and the separators that JSON allows but JavaScript takes as line breaks.
bool invisible(uint32_t c)
{
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF;
}
}

std::string jsonEscaped(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 8);
    while (!text.empty())
    {
        const Decoded next = decode(text);
        if (next.character == kInvalid) out += "\xEF\xBF\xBD";
        else if (next.character == '"' || next.character == '\\') (out += '\\') += (char)next.character;
        else if (invisible(next.character)) out += std::format("\\u{:04x}", next.character);
        else out += text.substr(0, next.bytes);
        text.remove_prefix(next.bytes);
    }
    return out;
}

std::string jsonNumber(double value, int decimals)
{
    if (!std::isfinite(value)) return "null";
    std::string text = std::format("{:.{}f}", value, decimals);
    if (text.contains('.'))
    {
        text.erase(text.find_last_not_of('0') + 1);
        if (text.ends_with('.')) text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

void JsonWriter::next(std::string_view name)
{
    if (!filled_.empty())
    {
        if (filled_.back()) text_ += ',';
        filled_.back() = true;
        (text_ += '\n').append(2 * filled_.size(), ' ');
    }
    if (!name.empty()) text_ += '"' + jsonEscaped(name) + "\": ";
}

void JsonWriter::raw(std::string_view name, std::string_view value)
{
    next(name);
    text_ += value;
}

void JsonWriter::open(std::string_view name, char bracket)
{
    next(name);
    text_ += bracket;
    filled_.push_back(false);
}

void JsonWriter::close(char bracket)
{
    const bool filled = filled_.back();
    filled_.pop_back();
    if (filled) (text_ += '\n').append(2 * filled_.size(), ' ');
    text_ += bracket;
}
}

#include "remote/message.h"

#include <algorithm>

namespace kprof::remote
{
namespace
{
constexpr char kSeparator = '\t';

bool isName(std::string_view text)
{
    return !text.empty() && text.size() <= 32 && std::ranges::all_of(text, [](char c) { return c >= 'a' && c <= 'z'; });
}

// A value can carry anything, such as the name of a program, but no separators.
std::string escape(std::string_view text)
{
    constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const char c : text)
    {
        const auto byte = (unsigned char)c;
        if (byte < 0x20 || c == '%') (out += '%') += { kDigits[byte >> 4], kDigits[byte & 15] };
        else out += c;
    }
    return out;
}

std::optional<std::string> unescape(std::string_view text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if ((unsigned char)text[i] < 0x20) return std::nullopt;
        if (text[i] != '%') { out += text[i]; continue; }
        unsigned byte = 0;
        if (i + 2 >= text.size()) return std::nullopt;
        const char* digits = text.data() + i + 1;
        if (const auto [end, error] = std::from_chars(digits, digits + 2, byte, 16); error != std::errc() || end != digits + 2) return std::nullopt;
        out += (char)byte;
        i += 2;
    }
    return out;
}
}

std::optional<Message> Message::parse(std::string_view line)
{
    if (line.size() > kMaxBytes || line.ends_with(kSeparator)) return std::nullopt;
    Message message;
    for (bool first = true; first || !line.empty(); first = false)
    {
        const size_t end = std::min(line.find(kSeparator), line.size());
        const std::string_view part = line.substr(0, end);
        line.remove_prefix(std::min(end + 1, line.size()));
        if (first)
        {
            if (!isName(part)) return std::nullopt;
            message.verb_ = part;
            continue;
        }
        const size_t equals = part.find('=');
        if (equals == std::string_view::npos || !isName(part.substr(0, equals)) || message.fields_.size() == kMaxFields) return std::nullopt;
        auto value = unescape(part.substr(equals + 1));
        if (!value || message.find(part.substr(0, equals))) return std::nullopt;
        message.fields_.emplace_back(part.substr(0, equals), std::move(*value));
    }
    return message;
}

std::string Message::serialize() const
{
    std::string line = verb_;
    for (const auto& [key, value] : fields_) ((line += kSeparator) += key + '=') += escape(value);
    return line;
}

const std::string* Message::find(std::string_view key) const
{
    const auto field = std::ranges::find(fields_, key, &std::pair<std::string, std::string>::first);
    return field == fields_.end() ? nullptr : &field->second;
}

std::string Message::text(std::string_view key) const
{
    const std::string* value = find(key);
    return value ? *value : std::string();
}

bool Message::read(std::string_view key, bool& value) const
{
    unsigned number = value;
    if (!read(key, number, 0u, 1u)) return false;
    value = number != 0;
    return true;
}
}

#pragma once
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The messages between the window and the recorder, which runs as administrator.
namespace kprof::remote
{
// A verb and named values, in one line of text. What arrives is not trusted: a value is only used
// after checking its type and range.
class Message
{
public:
    static constexpr size_t kMaxBytes = 16 * 1024, kMaxFields = 64;

    Message() = default;
    explicit Message(std::string verb) : verb_(std::move(verb)) {}

    // Empty if it is not a well-formed message.
    static std::optional<Message> parse(std::string_view line);
    std::string serialize() const;

    const std::string& verb() const { return verb_; }
    const std::vector<std::pair<std::string, std::string>>& fields() const { return fields_; }
    const std::string* find(std::string_view key) const;
    std::string text(std::string_view key) const;                   // empty if it is missing

    Message& set(std::string key, std::string value) { fields_.emplace_back(std::move(key), std::move(value)); return *this; }
    Message& set(std::string key, const char* value) { return set(std::move(key), std::string(value)); }
    template <class Number> Message& set(std::string key, Number value) requires std::is_arithmetic_v<Number>
    {
        if constexpr (std::is_same_v<Number, bool>) return set(std::move(key), std::string(value ? "1" : "0"));
        else
        {
            char digits[64];
            const auto end = std::to_chars(digits, digits + sizeof(digits), value);
            return set(std::move(key), std::string(digits, end.ptr));
        }
    }

    // Leaves `value` alone if the field is missing. False if it is there and is not valid.
    template <class Number> bool read(std::string_view key, Number& value, Number min, Number max) const
    {
        const std::string* text = find(key);
        if (!text) return true;
        Number found{};
        const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), found);
        if (error != std::errc() || end != text->data() + text->size() || !(found >= min && found <= max)) return false;
        value = found;
        return true;
    }
    bool read(std::string_view key, bool& value) const;

private:
    std::string verb_;
    std::vector<std::pair<std::string, std::string>> fields_;
};
}

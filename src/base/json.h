#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Writes JSON (RFC 8259) for other programs to read. The output is always valid, whatever the input.
namespace kprof
{
// The inside of a string, without its quotes. Invalid UTF-8 becomes U+FFFD. Invisible characters and those that reverse
// the text are escaped (\u202e), so they have no effect where the file is shown.
std::string jsonEscaped(std::string_view text);
// With at most that many decimals. "null" for infinity and NaN, which JSON cannot represent.
std::string jsonNumber(double value, int decimals = 4);

// Takes care of commas, line breaks and indentation:
//
//     JsonWriter json;
//     json.beginObject();
//     json.field("frames", 120);
//     json.field("low_1_percent_fps", stats.low1);     // null if it is empty
//     json.endObject();
class JsonWriter
{
public:
    void beginObject(std::string_view name = {}) { open(name, '{'); }
    void endObject() { close('}'); }
    void beginArray(std::string_view name = {}) { open(name, '['); }
    void endArray() { close(']'); }

    // With an empty name, adds an element to an array.
    void field(std::string_view name, std::string_view value) { raw(name, '"' + jsonEscaped(value) + '"'); }
    void field(std::string_view name, const char* value) { field(name, std::string_view(value)); }     // without this overload it would convert to bool
    void field(std::string_view name, bool value) { raw(name, value ? "true" : "false"); }
    void field(std::string_view name, double value) { raw(name, jsonNumber(value)); }
    void field(std::string_view name, int64_t value) { raw(name, std::to_string(value)); }
    void field(std::string_view name, uint64_t value) { raw(name, std::to_string(value)); }
    void field(std::string_view name, int value) { raw(name, std::to_string(value)); }
    void field(std::string_view name, uint32_t value) { raw(name, std::to_string(value)); }
    template <class Value> void field(std::string_view name, const std::optional<Value>& value)
    {
        if (value) field(name, *value);
        else null(name);
    }
    void null(std::string_view name) { raw(name, "null"); }

    std::string take() { return std::move(text_) + "\n"; }

private:
    void open(std::string_view name, char bracket);
    void close(char bracket);
    void raw(std::string_view name, std::string_view value);
    void next(std::string_view name);

    std::string text_;
    std::vector<bool> filled_;          // one per open object or array: whether it already has an element
};
}

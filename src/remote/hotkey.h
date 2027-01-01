#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kprof::remote
{
// A combination that works from any program, such as Ctrl+Shift+F9.
struct Hotkey
{
    bool ctrl = false, shift = false, alt = false;
    std::string key;                                // one of hotkeyNames(); empty = none

    bool operator==(const Hotkey&) const = default;
    // A bare letter, or Delete, is not valid: it would stop working in every other program.
    bool valid() const;
    unsigned modifiers() const;                     // for RegisterHotKey
    unsigned virtualKey() const;                    // 0 if there is none
};

const std::vector<std::string>& hotkeyNames();
std::string describe(const Hotkey& hotkey);         // "Ctrl+Shift+F9", or "none"
std::optional<Hotkey> parseHotkey(std::string_view text);
}

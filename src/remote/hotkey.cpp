#include "remote/hotkey.h"

#include <windows.h>
#include <algorithm>

namespace kprof::remote
{
namespace
{
constexpr std::string_view kNone = "none";
constexpr std::pair<std::string_view, unsigned> kNamedKeys[] = {
    { "Insert", VK_INSERT }, { "Delete", VK_DELETE }, { "Home", VK_HOME }, { "End", VK_END }, { "PageUp", VK_PRIOR }, { "PageDown", VK_NEXT },
    { "Pause", VK_PAUSE }, { "ScrollLock", VK_SCROLL } };

bool isFunctionKey(std::string_view key) { return key.size() > 1 && key[0] == 'F' && key[1] >= '0' && key[1] <= '9'; }
}

const std::vector<std::string>& hotkeyNames()
{
    static const std::vector<std::string> names = [] {
        std::vector<std::string> all;
        // F12 is left out: Windows reserves it for debuggers.
        for (int i = 1; i <= 24; ++i) if (i != 12) all.push_back("F" + std::to_string(i));
        for (const auto& [name, code] : kNamedKeys) all.emplace_back(name);
        for (char c = 'A'; c <= 'Z'; ++c) all.emplace_back(1, c);
        for (char c = '0'; c <= '9'; ++c) all.emplace_back(1, c);
        return all;
    }();
    return names;
}

bool Hotkey::valid() const
{
    if (!virtualKey()) return false;
    return ctrl || alt || isFunctionKey(key) || key == "Pause" || key == "ScrollLock";
}

unsigned Hotkey::modifiers() const { return (ctrl ? MOD_CONTROL : 0u) | (shift ? MOD_SHIFT : 0u) | (alt ? MOD_ALT : 0u) | MOD_NOREPEAT; }

unsigned Hotkey::virtualKey() const
{
    if (!std::ranges::contains(hotkeyNames(), key)) return 0;
    if (isFunctionKey(key)) return VK_F1 + (unsigned)std::stoi(key.substr(1)) - 1;
    if (key.size() == 1) return (unsigned char)key[0];     // letters and digits are their own code
    return std::ranges::find(kNamedKeys, key, &std::pair<std::string_view, unsigned>::first)->second;
}

std::string describe(const Hotkey& hotkey)
{
    if (hotkey.key.empty()) return std::string(kNone);
    return std::string(hotkey.ctrl ? "Ctrl+" : "") + (hotkey.shift ? "Shift+" : "") + (hotkey.alt ? "Alt+" : "") + hotkey.key;
}

std::optional<Hotkey> parseHotkey(std::string_view text)
{
    Hotkey hotkey;
    if (text == kNone) return hotkey;
    auto take = [&](std::string_view prefix) {
        if (!text.starts_with(prefix)) return false;
        text.remove_prefix(prefix.size());
        return true;
    };
    hotkey.ctrl = take("Ctrl+");
    hotkey.shift = take("Shift+");
    hotkey.alt = take("Alt+");
    hotkey.key = text;
    if (!hotkey.valid()) return std::nullopt;
    return hotkey;
}
}

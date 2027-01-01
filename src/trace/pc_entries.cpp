#include "trace/environment_event.h"

#include <algorithm>
#include <charconv>
#include <string_view>

// Decodes the environment entries written by capture/processor_layout, capture/screens and capture/environment.
namespace kprof
{
namespace
{
constexpr uint32_t kNone = UINT32_MAX;

// Parses a text from left to right. After the first error everything else fails too and ok() is false.
class Entry
{
public:
    explicit Entry(std::string_view text) : text_(text) {}

    template <class T> T number(int base = 10)
    {
        T value{};
        const auto [end, error] = std::from_chars(text_.data(), text_.data() + text_.size(), value, base);
        if (error != std::errc{}) return fail(), T{};
        text_.remove_prefix((size_t)(end - text_.data()));
        return value;
    }
    bool next(char c)
    {
        if (!text_.starts_with(c)) return false;
        text_.remove_prefix(1);
        return true;
    }
    void expect(char c) { if (!next(c)) fail(); }
    std::string_view word()
    {
        const std::string_view found = text_.substr(0, text_.find(' '));
        text_.remove_prefix(found.size());
        return found;
    }
    std::string_view rest() const { return text_; }
    bool ended() const { return text_.empty(); }
    bool ok() const { return ok_; }

private:
    void fail() { ok_ = false, text_ = {}; }
    std::string_view text_;
    bool ok_ = true;
};

// "0-5,12:value 6-11:value": the value of each list of CPUs, and which list each CPU is in. Empty if a CPU is out of range or in two lists.
struct Lists
{
    std::vector<uint64_t> values;
    std::vector<uint32_t> of;       // by CPU; kNone if it is in none
    bool whole() const { return !of.empty() && !std::ranges::contains(of, kNone); }
};
Lists readLists(std::string_view text, uint32_t cpus)
{
    Lists lists;
    lists.of.assign(cpus, kNone);
    Entry in(text);
    do
    {
        do
        {
            const uint32_t first = in.number<uint32_t>(), last = in.next('-') ? in.number<uint32_t>() : first;
            if (!in.ok() || last < first || last >= cpus) return {};
            for (uint32_t cpu = first; cpu <= last; ++cpu)
                if (std::exchange(lists.of[cpu], (uint32_t)lists.values.size()) != kNone) return {};
        } while (in.next(','));
        in.expect(':');
        lists.values.push_back(in.number<uint64_t>());
        if (!in.ok()) return {};
    } while (in.next(' '));
    return in.ended() ? lists : Lists{};
}

std::vector<uint32_t> readGroups(std::string_view text, uint32_t cpus)
{
    constexpr uint32_t kLargest = 64;
    std::vector<uint32_t> groups;
    uint32_t sum = 0;
    Entry in(text);
    do
    {
        const uint32_t size = in.number<uint32_t>();
        if (!in.ok() || !size || size > kLargest || size > cpus - sum) return {};
        sum += size;
        groups.push_back(size);
    } while (in.next(' '));
    return in.ended() && sum == cpus ? groups : std::vector<uint32_t>{};
}

void readProcessor(Processor& processor, std::string_view key, std::string_view value, uint32_t cpus)
{
    constexpr uint64_t kMostClass = 255, kMostKb = 1ull << 30, kMostMhz = 100'000;
    if (key == "cpu_groups") { processor.groups = readGroups(value, cpus); return; }
    const Lists lists = readLists(value, cpus);
    if (lists.of.empty()) return;
    auto below = [&](uint64_t most) { return std::ranges::all_of(lists.values, [&](uint64_t v) { return v <= most; }); };
    if (key == "cpu_kinds" && lists.whole() && below(kMostClass))
        for (uint32_t list : lists.of) processor.kinds.push_back((uint8_t)lists.values[list]);
    else if (key == "cpu_speeds" && lists.whole() && below(kMostMhz))
        for (uint32_t list : lists.of) processor.mhz.push_back((uint32_t)lists.values[list]);
    else if (key == "cpu_caches" && below(kMostKb))
    {
        for (uint64_t kb : lists.values) processor.caches.push_back({ kb << 10 });
        processor.cacheOf = lists.of;
    }
}

std::optional<GraphicsAdapter> readCard(std::string_view text)
{
    GraphicsAdapter card;
    Entry in(text);
    card.luid = in.number<uint64_t>(16);
    in.expect(' ');
    const std::string_view scheduling = in.word();
    in.expect(' ');
    const std::string_view driver = in.word();
    in.expect(' ');
    if (!in.ok() || in.ended() || !card.luid) return std::nullopt;
    if (scheduling == "on" || scheduling == "off") card.hardwareScheduling = scheduling == "on";
    if (driver != "?") card.driver = driver;
    card.name = in.rest();
    return card;
}

std::optional<Screen> readScreen(std::string_view text)
{
    constexpr uint32_t kLargest = 100'000, kMostHz = 2000;
    constexpr int32_t kFarthest = 1'000'000;
    Screen screen;
    Entry in(text);
    screen.luid = in.number<uint64_t>(16);
    auto read = [&](auto& field) { in.expect(' '); field = in.number<std::remove_reference_t<decltype(field)>>(); };
    read(screen.source), read(screen.x), read(screen.y), read(screen.width), read(screen.height), read(screen.hz), read(screen.mostHz);
    if (!in.ok() || !in.ended() || !screen.width || !screen.height || screen.width > kLargest || screen.height > kLargest || !screen.hz || screen.hz > kMostHz
        || screen.x < -kFarthest || screen.x > kFarthest || screen.y < -kFarthest || screen.y > kFarthest) return std::nullopt;
    if (screen.mostHz > kMostHz || screen.mostHz < screen.hz) screen.mostHz = 0;
    return screen;
}
}

Pc takePc(EnvironmentList& environment, uint32_t cpus)
{
    Pc pc;
    bool allCards = true, allScreens = true;
    std::erase_if(environment, [&](const auto& entry)
    {
        const auto& [key, value] = entry;
        constexpr std::string_view kProcessor[] = { "cpu_groups", "cpu_kinds", "cpu_caches", "cpu_speeds" };
        if (std::ranges::contains(kProcessor, key)) { readProcessor(pc.processor, key, value, cpus); return true; }
        if (key.starts_with("adapter_"))
        {
            if (auto card = readCard(value)) pc.cards.push_back(std::move(*card)); else allCards = false;
            return true;
        }
        if (key.starts_with("screen_"))
        {
            if (auto screen = readScreen(value)) pc.screens.push_back(*screen); else allScreens = false;
            return true;
        }
        return false;
    });
    // If one could not be read, the others would look like all there are.
    if (!allCards) pc.cards.clear();
    if (!allScreens) pc.screens.clear();
    return pc;
}

std::vector<WindowPlace> decodeWindows(Payload data)
{
    constexpr size_t kMost = 4096;
    std::vector<WindowPlace> windows;
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    while (!text.empty() && windows.size() < kMost)
    {
        const std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        Entry in(line);
        WindowPlace window;
        window.process = in.number<uint32_t>();
        in.expect(' ');
        window.luid = in.number<uint64_t>(16);
        in.expect(' ');
        window.source = in.number<uint32_t>();
        if (in.ok() && in.ended() && window.process && window.luid) windows.push_back(window);
    }
    return windows;
}
}

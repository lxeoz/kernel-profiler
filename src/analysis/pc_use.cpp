#include "analysis/pc_use.h"
#include "analysis/cpu_layout.h"

#include <algorithm>
#include <format>
#include <map>

namespace kprof
{
namespace
{
constexpr double kWorthCounting = 0.05;         // share of the GPU work of a program, to say that it used a card
constexpr double kNearlyAlways = 0.9;           // share of its frames, to say that it was on a screen
constexpr size_t kEnoughFrames = 30;

using Settings = std::vector<std::pair<std::string, std::string>>;

const Screen* screenAt(const Trace& trace, uint64_t luid, uint32_t source)
{
    const auto found = std::ranges::find_if(trace.pc.screens, [&](const Screen& s) { return s.luid == luid && s.source == source; });
    return luid && found != trace.pc.screens.end() ? &*found : nullptr;
}

// The screen that showed the frames that did not go through the desktop compositor.
const Screen* screenOfFlips(const Trace& trace, uint32_t process)
{
    std::map<uint32_t, size_t> outputs;
    size_t all = 0;
    for (const GameFrame& frame : trace.graphics.frames)
        if (frame.process == process && frame.output < trace.graphics.outputs.size()) ++outputs[frame.output], ++all;
    if (all < kEnoughFrames) return nullptr;
    const auto& [output, frames] = *std::ranges::max_element(outputs, {}, [](const auto& entry) { return entry.second; });
    if ((double)frames < kNearlyAlways * (double)all) return nullptr;
    return screenAt(trace, trace.graphics.outputs[output].luid, trace.graphics.outputs[output].source);
}

bool flipsDisagree(const Trace& trace, uint32_t process, const Screen* screen)
{
    size_t elsewhere = 0, all = 0;
    for (const GameFrame& frame : trace.graphics.frames)
    {
        if (frame.process != process || frame.output >= trace.graphics.outputs.size()) continue;
        const ScreenOutput& output = trace.graphics.outputs[frame.output];
        ++all;
        elsewhere += output.luid && screenAt(trace, output.luid, output.source) != screen;
    }
    return (double)elsewhere > (1 - kNearlyAlways) * (double)all;
}

const Screen* screenOfWindow(const Trace& trace, uint32_t process)
{
    const Screen* found = nullptr;
    for (const WindowPlace& window : trace.pc.windows)
    {
        if (window.process != process) continue;
        const Screen* screen = screenAt(trace, window.luid, window.source);
        if (!screen || (found && screen != found)) return nullptr;
        found = screen;
    }
    return found && !flipsDisagree(trace, process, found) ? found : nullptr;
}

std::string modeOf(const Screen& screen) { return std::format("{}x{}@{}", screen.width, screen.height, screen.hz); }

// "A (first), B (second)", or a single value if all the items share it.
template <class Item, class Value, class Name> std::string valueOfEach(const std::vector<const Item*>& items, Value value, Name name)
{
    if (std::ranges::all_of(items, [&](const Item* item) { return value(*item) == value(*items[0]); })) return items.empty() ? std::string() : value(*items[0]);
    std::string text;
    for (const Item* item : items) text += (text.empty() ? "" : ", ") + std::format("{} ({})", value(*item).empty() ? "unknown" : value(*item), name(*item));
    return text;
}

template <class Item, class Name> std::string names(const std::vector<const Item*>& items, Name name)
{
    std::string text;
    for (const Item* item : items) text += (text.empty() ? "" : ", ") + name(*item);
    return text;
}

template <class Item> std::vector<const Item*> pointers(const std::vector<Item>& items)
{
    std::vector<const Item*> list;
    for (const Item& item : items) list.push_back(&item);
    return list;
}

Settings cardSettings(const Trace& trace, uint32_t process)
{
    std::vector<const GraphicsAdapter*> used, others;
    const std::vector<CardUse> uses = cardsOf(trace, process);
    for (const CardUse& use : uses) used.push_back(use.card);
    for (const GraphicsAdapter& card : trace.pc.cards)
        if (!std::ranges::contains(used, &card)) others.push_back(&card);
    const auto nameOf = [](const GraphicsAdapter& card) { return card.name; };
    std::string name;
    if (used.empty())
    {
        used.swap(others);
        name = process == kNoIndex ? names(used, nameOf) : std::format("Not known which one the game used: {}", names(used, nameOf));
    }
    else if (used.size() == 1) name = used[0]->name;
    else
        for (const CardUse& use : uses) name += (name.empty() ? "" : ", ") + std::format("{} ({:.0f}% of the work)", use.card->name, 100 * use.use.share);
    return { { "gpu", name }, { "gpu_driver", valueOfEach(used, [](const GraphicsAdapter& card) { return card.driver; }, nameOf) },
        { "hags", valueOfEach(used, [](const GraphicsAdapter& card) { return std::string(!card.hardwareScheduling ? "" : *card.hardwareScheduling ? "on" : "off"); }, nameOf) },
        { "gpu_other", names(others, nameOf) } };
}

Settings screenSettings(const Trace& trace, uint32_t process)
{
    std::vector<const Screen*> used = pointers(trace.pc.screens), others;
    if (const Screen* own = screenOf(trace, process))
    {
        std::erase(used, own);
        others = std::exchange(used, { own });
    }
    const std::string modes = names(used, modeOf);
    return { { "display", used.size() < 2 || process == kNoIndex ? modes : std::format("Not known which one the game was on: {}", modes) },
        { "display_max_hz", valueOfEach(used, [](const Screen& screen) { return screen.mostHz ? std::to_string(screen.mostHz) : std::string(); }, modeOf) },
        { "display_other", names(others, modeOf) } };
}

// "3400", or "3400 (CPUs 0-15), 2400 (CPUs 16-23)"
Settings speedSettings(const Trace& trace)
{
    std::vector<uint32_t> speeds = trace.pc.processor.mhz;
    const auto first = [&](uint32_t mhz) { return (size_t)(std::ranges::find(trace.pc.processor.mhz, mhz) - trace.pc.processor.mhz.begin()); };
    std::ranges::sort(speeds, std::greater{});
    speeds.erase(std::ranges::unique(speeds).begin(), speeds.end());
    if (speeds.size() == 1) return { { "cpu_mhz", std::to_string(speeds[0]) } };
    std::string text;
    for (uint32_t mhz : speeds)
        text += (text.empty() ? "" : ", ") + std::format("{} ({})", mhz, severalCoreKinds(trace) ? coreKindText(trace, (uint32_t)first(mhz)) : std::format("CPU {}", first(mhz)));
    return { { "cpu_mhz", text } };
}
}

std::vector<AdapterUse> adaptersOf(const Trace& trace, uint32_t process)
{
    const Graphics& graphics = trace.graphics;
    std::map<uint64_t, double> work;
    double all = 0;
    for (const GpuPacket& packet : graphics.packets)
    {
        if (packet.process != process || packet.engine >= graphics.engines.size() || packet.t1 <= packet.t0) continue;
        work[graphics.engines[packet.engine].adapter] += (double)(packet.t1 - packet.t0);
        all += (double)(packet.t1 - packet.t0);
    }
    std::vector<AdapterUse> uses;
    for (const auto& [adapter, ticks] : work)
        if (ticks >= kWorthCounting * all) uses.push_back({ adapter, ticks / all });
    std::ranges::stable_sort(uses, std::greater{}, &AdapterUse::share);
    if (!uses.empty()) return uses;

    // Without GPU work, go by the card where the program had most video memory.
    uint64_t most = 0;
    for (const VideoMemoryReading& reading : trace.system.videoMemory)
        if (reading.process == process && reading.kind == VideoMemoryKind::Used && reading.bytes > most) most = reading.bytes, uses = { { reading.adapter, 1, false } };
    return uses;
}

const GraphicsAdapter* cardNamed(const Trace& trace, uint64_t adapter)
{
    const auto found = std::ranges::find(trace.pc.cards, adapter, &GraphicsAdapter::adapter);
    return adapter && found != trace.pc.cards.end() ? &*found : nullptr;
}

std::vector<CardUse> cardsOf(const Trace& trace, uint32_t process)
{
    if (trace.pc.cards.size() == 1) return { { &trace.pc.cards[0] } };
    std::vector<CardUse> cards;
    if (process == kNoIndex || trace.pc.cards.empty()) return cards;
    for (const AdapterUse& use : adaptersOf(trace, process))
    {
        const GraphicsAdapter* card = cardNamed(trace, use.adapter);
        if (!card) return {};                   // an incomplete list would look like the whole one
        cards.push_back({ card, use });
    }
    return cards;
}

const Screen* screenOf(const Trace& trace, uint32_t process)
{
    if (trace.pc.screens.size() == 1) return &trace.pc.screens[0];
    if (process == kNoIndex || trace.pc.screens.empty()) return nullptr;
    const Screen* screen = screenOfFlips(trace, process);
    return screen ? screen : screenOfWindow(trace, process);
}

Settings pcSettings(const Trace& trace, uint32_t process)
{
    Settings settings;
    auto put = [&](const Settings& rows) { for (const auto& row : rows) if (!row.second.empty()) settings.push_back(row); };
    auto isOneOf = [](std::string_view key, std::initializer_list<std::string_view> keys) { return std::ranges::contains(keys, key); };
    for (const auto& entry : trace.environment)
    {
        const std::string& key = entry.first;
        if (!trace.pc.cards.empty() && isOneOf(key, { "gpu", "gpu_driver", "hags" }))
        {
            if (key == "gpu") put(cardSettings(trace, process));
        }
        else if (!trace.pc.screens.empty() && isOneOf(key, { "display", "display_max_hz" }))
        {
            if (key == "display") put(screenSettings(trace, process));
        }
        else if (key == "cpu_mhz" && !trace.pc.processor.mhz.empty()) put(speedSettings(trace));
        else settings.push_back(entry);
        if (key == "shared_cores") put({ { "core_kinds", coreKindsText(trace) }, { "l3_caches", cachesText(trace) } });
    }
    return settings;
}
}

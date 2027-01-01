#include "analysis/gpu_clock.h"
#include "analysis/pc_use.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>

namespace kprof
{
namespace
{
constexpr uint8_t kBusy = 75;                   // percent of the time; with less, a card may lower its clock because it does not need more
constexpr double kEnoughSeconds = 1;            // of being busy, to know the usual clock
constexpr double kClearlyLower = 0.85, kAboutTheSame = 0.95;    // of the usual clock

uint64_t known(uint32_t mhz) { return mhz ? mhz : StepSeries::kUnknown; }

// Until when a reading holds.
int64_t endOf(const Trace& trace, std::span<const GpuReading* const> readings, size_t i)
{
    return i + 1 < readings.size() ? readings[i + 1]->time : std::max(trace.end, readings[i]->time);
}

std::map<uint64_t, std::vector<const GpuReading*>> readingsByCard(const Trace& trace)
{
    std::map<uint64_t, std::vector<const GpuReading*>> cards;
    for (const GpuReading& reading : trace.system.gpus) cards[reading.adapter].push_back(&reading);
    return cards;
}

bool wasBusy(const GpuReading& reading) { return reading.coreMhz && reading.use && *reading.use >= kBusy; }

std::optional<uint64_t> usualClock(const Trace& trace, std::span<const GpuReading* const> readings)
{
    std::map<uint32_t, int64_t> held;           // ticks at each clock
    int64_t total = 0;
    for (size_t i = 0; i < readings.size(); ++i)
        if (wasBusy(*readings[i]))
        {
            const int64_t length = endOf(trace, readings, i) - readings[i]->time;
            held[readings[i]->coreMhz] += length;
            total += length;
        }
    if (total <= 0 || (double)total < kEnoughSeconds * (double)trace.frequency) return std::nullopt;
    int64_t half = total / 2;
    for (const auto& [mhz, length] : held)
        if ((half -= length) <= 0) return mhz;
    return std::nullopt;
}

int64_t busyTicks(const Trace& trace, std::span<const GpuReading* const> readings)
{
    double busy = 0;
    for (size_t i = 0; i < readings.size(); ++i) busy += (double)(endOf(trace, readings, i) - readings[i]->time) * readings[i]->use.value_or(0) / 100;
    return (int64_t)busy;
}

std::optional<uint64_t> adapterOf(const Trace& trace, const std::set<uint64_t>& adapters, uint32_t process)
{
    if (adapters.size() == 1) return *adapters.begin();
    for (const AdapterUse& use : adaptersOf(trace, process))
        if (adapters.contains(use.adapter)) return use.adapter;
    return std::nullopt;
}
}

std::vector<GpuCard> gpuCards(const Trace& trace)
{
    std::vector<std::pair<int64_t, GpuCard>> found;
    for (const auto& [adapter, readings] : readingsByCard(trace))
    {
        GpuCard card{ .adapter = adapter };
        std::vector<StepSeries::Step> core, memory, use, power;
        for (const GpuReading* reading : readings)
        {
            core.push_back({ reading->time, known(reading->coreMhz) });
            memory.push_back({ reading->time, known(reading->memoryMhz) });
            use.push_back({ reading->time, reading->use ? *reading->use : StepSeries::kUnknown });
            card.mostCore = std::max<uint64_t>({ card.mostCore, reading->coreMhz, reading->mostCoreMhz });
            power.push_back({ reading->time, reading->power ? *reading->power : StepSeries::kUnknown });
        }
        card.core = { std::move(core), trace.end };
        card.memory = { std::move(memory), trace.end };
        card.use = { std::move(use), trace.end };
        card.usual = usualClock(trace, readings);
        card.power = { std::move(power), trace.end };
        if (card.core.extremes().most) found.emplace_back(busyTicks(trace, readings), std::move(card));
    }
    std::ranges::stable_sort(found, std::greater{}, [](const auto& entry) { return entry.first; });
    std::vector<GpuCard> cards;
    for (auto& [busy, card] : found) cards.push_back(std::move(card));
    return cards;
}

const GpuCard* cardOf(const Trace& trace, std::span<const GpuCard> cards, uint32_t process)
{
    std::set<uint64_t> adapters;
    for (const GpuCard& card : cards) adapters.insert(card.adapter);
    const auto adapter = adapterOf(trace, adapters, process);
    const auto found = std::ranges::find(cards, adapter, [](const GpuCard& card) { return std::optional(card.adapter); });
    return adapter && found != cards.end() ? &*found : nullptr;
}

std::vector<SlowGpuSpan> slowGpuSpans(const Trace& trace, uint32_t process)
{
    const auto cards = readingsByCard(trace);
    std::set<uint64_t> adapters;
    for (const auto& [adapter, readings] : cards) adapters.insert(adapter);
    const auto adapter = adapterOf(trace, adapters, process);
    if (!adapter) return {};
    const std::vector<const GpuReading*>& readings = cards.at(*adapter);
    const auto usual = usualClock(trace, readings);
    if (!usual) return {};
    std::vector<SlowGpuSpan> spans;
    for (size_t i = 0; i < readings.size(); ++i)
    {
        const GpuReading& reading = *readings[i];
        if (!wasBusy(reading) || (double)reading.coreMhz >= kClearlyLower * (double)*usual) continue;
        if (const int64_t t1 = endOf(trace, readings, i); t1 > reading.time) spans.push_back({ reading.time, t1, reading.coreMhz, *usual, reading.power });
    }
    return spans;
}

std::string mhzText(uint64_t mhz) { return mhz >= 1000 ? std::format("{:.2f} GHz", (double)mhz / 1000) : std::format("{} MHz", mhz); }

std::string slowGpuText(const SlowGpuSpan& slow)
{
    std::string text = std::format("The graphics card had work and went at {}, when its usual speed in this capture is {}.", mhzText(slow.mhz), mhzText(slow.usual));
    // Only a fact and not the reason: the power limit of the card may have been changed.
    return slow.power ? text + std::format(" It was using {}% of the power it is made for.", *slow.power) : text;
}

std::string sameGpuSpeedText(const Trace& trace, uint32_t process, int64_t t0, int64_t t1)
{
    const std::vector<GpuCard> cards = gpuCards(trace);
    const GpuCard* card = cardOf(trace, cards, process);
    if (!card || !card->usual) return {};
    const auto speed = card->core.within(t0, t1);
    if (!speed || (double)speed->least < kAboutTheSame * (double)*card->usual) return {};
    return std::format("The graphics card was not going slower then: it was at {}, and its usual speed in this capture is {}. What took longer was the work itself.", mhzText(speed->least), mhzText(*card->usual));
}
}

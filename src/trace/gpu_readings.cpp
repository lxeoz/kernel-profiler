#include "trace/gpu_readings.h"
#include "base/event_sources.h"
#include "trace/payload_reader.h"

#include <algorithm>
#include <span>

namespace kprof
{
namespace
{
constexpr USHORT kReading = 1, kAdapterReport = 110;
constexpr uint32_t kMostMhz = 100'000, kMostPower = 5000;    // tenths of a percent

uint32_t clock(Reader& in)
{
    const uint32_t mhz = in.get<uint32_t>();
    return mhz <= kMostMhz ? mhz : 0;
}

// Fills `use` in the readings of one card, which come in time order: how long it worked from each reading to the next.
void measureUse(std::span<GpuReading* const> readings, const Graphics& graphics, int64_t end)
{
    struct Engine { int64_t until = INT64_MIN; std::vector<int64_t> busy; };
    std::map<uint32_t, Engine> engines;
    auto endOf = [&](size_t i) { return i + 1 < readings.size() ? readings[i + 1]->time : std::max(end, readings[i]->time); };
    for (const GpuPacket& packet : graphics.packets)
    {
        if (packet.engine >= graphics.engines.size() || graphics.engines[packet.engine].adapter != readings[0]->adapter) continue;
        Engine& engine = engines[packet.engine];
        engine.busy.resize(readings.size());
        int64_t t0 = std::max({ packet.t0, engine.until, readings[0]->time });      // packets can overlap: each instant counts once
        engine.until = std::max(engine.until, packet.t1);
        if (t0 >= packet.t1) continue;
        for (size_t i = (size_t)(std::ranges::upper_bound(readings, t0, {}, &GpuReading::time) - readings.begin()) - 1; i < readings.size() && t0 < packet.t1; ++i)
        {
            const int64_t t1 = std::min(packet.t1, endOf(i));
            if (t1 > t0) engine.busy[i] += t1 - t0, t0 = t1;
        }
    }
    for (size_t i = 0; i < readings.size(); ++i)
    {
        const int64_t length = endOf(i) - readings[i]->time;
        if (length <= 0) continue;
        // The engines work in parallel: the card is as busy as the busiest one.
        int64_t most = 0;
        for (const auto& [index, engine] : engines) most = std::max(most, engine.busy[i]);
        readings[i]->use = (uint8_t)std::clamp((double)most * 100 / (double)length + 0.5, 0.0, 100.0);
    }
}
}

std::optional<GpuReading> decodeGpuReading(Payload data)
{
    Reader in(data);
    GpuReading reading;
    reading.adapter = in.get<uint64_t>();
    reading.time = in.get<int64_t>();
    reading.coreMhz = clock(in);
    reading.mostCoreMhz = clock(in);
    reading.memoryMhz = clock(in);
    reading.mostMemoryMhz = clock(in);
    const uint32_t power = in.get<uint16_t>();
    in.skip(6);
    if (!in.ok() || reading.time <= 0) return std::nullopt;
    if (power && power <= kMostPower) reading.power = (uint16_t)((power + 5) / 10);
    return reading;
}

std::optional<AdapterNames> decodeAdapterNames(Payload data)
{
    Reader in(data);
    AdapterNames names;
    names.adapter = in.get<uint64_t>();
    in.skip(in.get<uint32_t>());        // the first bytes of its PCI configuration
    in.skip(9 * 4);                     // links with other cards, bus, model and revision
    names.luid = in.get<uint64_t>();
    return in.ok() && names.adapter ? std::optional(names) : std::nullopt;
}

std::set<uint64_t> workingAdapters(const Graphics& graphics)
{
    std::set<uint64_t> adapters;
    for (const GpuPacket& packet : graphics.packets)
        if (packet.engine < graphics.engines.size()) adapters.insert(graphics.engines[packet.engine].adapter);
    return adapters;
}

void GpuReadings::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const Payload data{ static_cast<const uint8_t*>(record.UserData), record.UserDataLength };
    if (header.ProviderId == source::OwnGpu && header.EventDescriptor.Id == kReading && header.EventDescriptor.Version == 0)
    {
        // The event is written after the reading it describes.
        if (const auto reading = decodeGpuReading(data); reading && reading->time <= header.TimeStamp.QuadPart) readings_.push_back(*reading);
    }
    else if (header.ProviderId == source::DxgKrnl && header.EventDescriptor.Id == kAdapterReport && header.EventDescriptor.Version >= 1)
    {
        if (const auto names = decodeAdapterNames(data)) adapters_[names->luid] = names->adapter;
    }
}

void GpuReadings::match(const Graphics& graphics)
{
    std::set<uint64_t> cards;
    for (const GpuReading& reading : readings_) cards.insert(reading.adapter);
    const std::set<uint64_t> working = workingAdapters(graphics);
    // If no event named them but there is only one card, there is no doubt.
    if (adapters_.empty() && cards.size() == 1 && working.size() == 1) adapters_[*cards.begin()] = *working.begin();
    for (GpuReading& reading : readings_)
        if (const auto known = adapters_.find(reading.adapter); known != adapters_.end()) reading.adapter = known->second;
}

std::vector<GpuReading> GpuReadings::take(const Graphics& graphics, int64_t end)
{
    match(graphics);
    std::ranges::stable_sort(readings_, {}, &GpuReading::time);
    std::map<uint64_t, std::vector<GpuReading*>> cards;
    for (GpuReading& reading : readings_) cards[reading.adapter].push_back(&reading);
    for (const auto& [adapter, readings] : cards)
        // For a card that could not be matched, it is not known which packets are its own.
        if (std::ranges::any_of(adapters_, [&](const auto& known) { return known.second == adapter; }) && !graphics.packets.empty()) measureUse(readings, graphics, end);
    return std::move(readings_);
}
}

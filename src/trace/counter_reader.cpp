#include "trace/counter_reader.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <ranges>

namespace kprof
{
namespace
{
std::vector<std::string> commaSeparated(std::string_view text)
{
    std::vector<std::string> items;
    for (auto item : std::views::split(text, ',')) if (!item.empty()) items.emplace_back(item.begin(), item.end());
    return items;
}

std::string_view valueOf(const EnvironmentList& environment, std::string_view key)
{
    auto found = std::ranges::find(environment, key, &EnvironmentList::value_type::first);
    return found == environment.end() ? std::string_view() : found->second;
}
}

void CounterOutline::finish(const EnvironmentList& environment)
{
    if (names_.empty()) names_ = commaSeparated(valueOf(environment, "hardware_counters"));
    if (names_.size() > kMaxCounters) names_.clear();
    sampledName_ = valueOf(environment, "sampled_counter");
}

CounterReader::CounterReader(CounterOutline outline, uint32_t cpus, int64_t frequency)
    : outline_(std::move(outline)), timeline_(outline_.names_, cpus, frequency)
{
}

void CounterReader::onEvent(const EVENT_RECORD& record, uint32_t cpu, int64_t time)
{
    if (outline_.names_.empty() || outline_.disturbed_.contains(cpu)) return;
    for (USHORT i = 0; i < record.ExtendedDataCount; ++i)
    {
        const EVENT_HEADER_EXTENDED_DATA_ITEM& item = record.ExtendedData[i];
        std::array<uint64_t, kMaxCounters> reading{};
        if (item.ExtType != EVENT_HEADER_EXT_TYPE_PMC_COUNTERS || item.DataSize > sizeof(reading)) continue;
        memcpy(reading.data(), reinterpret_cast<const void*>(item.DataPtr), item.DataSize);
        timeline_.add(cpu, time, std::span(reading).first(item.DataSize / sizeof(uint64_t)));
        return;
    }
}

bool CounterReader::wants(const CounterSampleEvent& event)
{
    if (!source_) source_ = event.source;
    return event.source == source_;
}

Counters CounterReader::finish()
{
    counters_.cpus = timeline_.take();
    // Names without a single reading: Windows could not record what was asked for.
    if (std::ranges::none_of(counters_.cpus, [](const CpuCounters& c) { return c.times.size() > 1; }) && outline_.disturbed_.empty()) return {};
    counters_.names = outline_.names_;
    counters_.disturbedCpus = (uint32_t)outline_.disturbed_.size();
    if (auto source = outline_.sources_.find(source_); source != outline_.sources_.end())
    {
        counters_.sampledName = source->second.name;
        counters_.sampledEvery = source->second.interval;
    }
    if (counters_.sampledName.empty()) counters_.sampledName = outline_.sampledName_;
    if (counters_.samples.empty()) counters_.sampledName.clear();
    if (counters_.sampledName.empty()) counters_.samples.clear();
    return std::move(counters_);
}
}

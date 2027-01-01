#include "graphics/scheduling_log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>

namespace kprof
{
namespace
{
// An entry of the log as it comes in the event.
struct RawEntry { uint64_t gpuTime, reserved, context, operation; };
static_assert(sizeof(RawEntry) == 32);
constexpr uint64_t kSwitchOut = 0, kSwitchIn = 1;
constexpr size_t kMaxEntries = 32'000'000;      // about 1 GB, which is hours of play. The rest is ignored

// Converts GPU time to QPC by interpolating between the two clock pairs around it. The clocks drift apart by tens of parts per
// million, so one pair is not enough.
class GpuClock
{
public:
    GpuClock(std::vector<SchedulingLog::ClockPair> pairs, uint64_t minBaseline)
    {
        std::ranges::sort(pairs, {}, &SchedulingLog::ClockPair::gpu);
        for (const auto& pair : pairs)
        {
            bool usable = pairs_.empty() || (pair.gpu > pairs_.back().gpu && pair.cpu >= pairs_.back().cpu + minBaseline);
            if (usable) pairs_.push_back(pair);
        }
    }

    explicit operator bool() const { return pairs_.size() >= 2; }

    int64_t toQpc(uint64_t gpu) const
    {
        auto next = std::ranges::upper_bound(pairs_, gpu, {}, &SchedulingLog::ClockPair::gpu);
        size_t i = std::clamp<size_t>(next - pairs_.begin(), 1, pairs_.size() - 1);
        // Beyond the last pair, use the speed of the whole capture. The last two may be only 20 ms apart, and the error of a
        // microsecond in each would grow to a third of a millisecond in ten seconds. If the two speeds differ too much, one of
        // the clocks jumped, as when the PC sleeps, and the whole capture is not a good reference.
        const bool beyond = next == pairs_.end();
        const auto& from = beyond ? pairs_.back() : pairs_[i - 1];
        double speed = speedBetween(pairs_[i - 1], pairs_[i]);
        if (const double whole = speedBetween(pairs_.front(), pairs_.back()); beyond && std::abs(whole / speed - 1) < kSameSpeed) speed = whole;
        const double ticks = double(int64_t(gpu - from.gpu)) * speed;
        return std::abs(ticks) < kMaxTicks ? int64_t(from.cpu) + std::llround(ticks) : 0;
    }

private:
    static constexpr double kSameSpeed = 0.0003;        // largest relative difference between two measures of the same speed
    static constexpr double kMaxTicks = 1e18;           // further away, the result may not fit in an int64_t
    static double speedBetween(const SchedulingLog::ClockPair& a, const SchedulingLog::ClockPair& b) { return double(b.cpu - a.cpu) / double(b.gpu - a.gpu); }

    std::vector<SchedulingLog::ClockPair> pairs_;
};
}

void SchedulingLog::add(EngineId engine, ClockPair first, ClockPair second, std::span<const std::byte> bytes)
{
    // Old pairs are valid too, even the one from when the PC started.
    constexpr uint64_t kMaxTime = uint64_t(INT64_MAX) / 2;
    for (const ClockPair& pair : { first, second })
        if (pair.cpu && pair.gpu && pair.cpu < kMaxTime && pair.gpu < kMaxTime) clocks_[engine.first].push_back(pair);

    auto& entries = entries_[engine];
    for (size_t at = 0; at + sizeof(RawEntry) <= bytes.size() && entries.size() < kMaxEntries; at += sizeof(RawEntry))
    {
        RawEntry raw;
        memcpy(&raw, bytes.data() + at, sizeof raw);
        // The log is a circular buffer, so there may be unused entries, and the oldest may be in the middle.
        if (raw.gpuTime == 0 || raw.gpuTime >= kMaxTime || raw.operation > kSwitchIn) continue;
        entries.push_back({ raw.gpuTime, raw.context, raw.operation == kSwitchIn });
    }
}

std::map<SchedulingLog::EngineId, SchedulingLog::EngineRuns> SchedulingLog::build()
{
    std::map<EngineId, EngineRuns> engines;
    std::map<uint64_t, GpuClock> clocks;
    for (auto& [adapter, pairs] : clocks_) clocks.emplace(adapter, GpuClock(std::move(pairs), minBaseline_));

    for (auto& [id, entries] : entries_)
    {
        auto clock = clocks.find(id.first);
        if (clock == clocks.end() || !clock->second || entries.empty()) continue;

        // When one context hands over the engine to another, the exit and the entry have the same time. The exit goes first.
        std::ranges::sort(entries, {}, [](const Entry& e) { return std::tuple(e.gpuTime, e.begins, e.context); });
        EngineRuns& engine = engines[id];
        engine.t0 = clock->second.toQpc(entries.front().gpuTime);
        engine.t1 = clock->second.toQpc(entries.back().gpuTime);

        const Entry* running = nullptr;
        for (const Entry& entry : entries)
        {
            // If an entry or an exit has no partner, it was lost in the buffer and that stretch is unknown.
            if (!entry.begins && running && running->context == entry.context)
                engine.runs.push_back({ entry.context, clock->second.toQpc(running->gpuTime), clock->second.toQpc(entry.gpuTime) });
            running = entry.begins ? &entry : nullptr;
        }
    }
    entries_.clear();
    clocks_.clear();
    return engines;
}
}

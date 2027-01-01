#include "trace/counter_timeline.h"

#include <algorithm>
#include <array>
#include <optional>

namespace kprof
{
namespace
{
// More than any counter of a core can advance: 10 events per cycle at 10 GHz. Time has steps of
// 0.1 us and the reading comes slightly after the timestamp.
constexpr double kMaxPerSecond = 1e11, kSlack = 1e5;
// Below the slowest clock of any PC, which is about 0.4 GHz. In stretches shorter than kMinSeconds it cannot be told.
constexpr double kMinHz = 3e8, kMinSeconds = 20e-6;

std::optional<uint64_t> advance(uint64_t from, uint64_t to, double most)
{
    if (to >= from) return (double)(to - from) <= most ? std::optional(to - from) : std::nullopt;
    for (int bits : { 32, 40, 48 })
    {
        const uint64_t turn = uint64_t{ 1 } << bits;
        if (from < turn && (double)(turn - from + to) <= most) return turn - from + to;
    }
    return std::nullopt;
}
}

CounterTimeline::CounterTimeline(const std::vector<std::string>& names, size_t cpus, int64_t frequency)
    : counters_(std::min(names.size(), kMaxCounters)), cycles_(rolesOf(names).cycles), ticksPerSecond_((double)frequency), cpus_(cpus), previous_(cpus * counters_)
{
}

void CounterTimeline::add(uint32_t cpu, int64_t time, std::span<const uint64_t> reading)
{
    if (!counters_ || reading.size() != counters_ || cpu >= cpus_.size()) return;
    CpuCounters& out = cpus_[cpu];
    const std::span previous = std::span(previous_).subspan(cpu * counters_, counters_);
    const size_t columns = counters_ + 1;
    if (out.times.empty())
    {
        out.times.push_back(time);
        out.totals.resize(columns);
        std::ranges::copy(reading, previous.begin());
        return;
    }

    const int64_t elapsed = std::max<int64_t>(time - out.times.back(), 0);
    const double most = (double)elapsed / ticksPerSecond_ * kMaxPerSecond + kSlack;
    std::array<uint64_t, kMaxCounters + 1> row{};
    row[0] = (uint64_t)elapsed;
    for (size_t i = 0; i < counters_; ++i)
    {
        const std::optional<uint64_t> more = advance(previous[i], reading[i], most);
        if (!more) { row = {}; break; }
        row[i + 1] = *more;
    }
    std::ranges::copy(reading, previous.begin());
    const double seconds = (double)elapsed / ticksPerSecond_;
    if (cycles_ >= 0 && (size_t)cycles_ < counters_ && seconds >= kMinSeconds && (double)row[(size_t)cycles_ + 1] < kMinHz * seconds) row = {};

    // Two readings in the same tick are stored as one: nothing can fall between them.
    if (elapsed)
    {
        out.times.push_back(time);
        out.totals.resize(out.totals.size() + columns);
        std::copy_n(out.totals.end() - (ptrdiff_t)(2 * columns), columns, out.totals.end() - (ptrdiff_t)columns);
    }
    for (size_t i = 0; i < columns; ++i) out.totals[out.totals.size() - columns + i] += row[i];
}
}

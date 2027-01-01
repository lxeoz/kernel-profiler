#include "analysis/network_use.h"

#include <algorithm>
#include <format>
#include <map>
#include <span>

namespace kprof
{
namespace
{
using Traffic = std::span<const NetworkTraffic>;

constexpr size_t kStopCheckEvery = 65536;       // pieces of traffic between two looks at the stop token

Traffic within(const Trace& trace, int64_t t0, int64_t t1)
{
    const std::vector<NetworkTraffic>& all = trace.network.traffic;
    const auto first = std::ranges::lower_bound(all, t0, {}, &NetworkTraffic::time), last = std::ranges::lower_bound(first, all.end(), t1, {}, &NetworkTraffic::time);
    return { first, last };
}

bool belongs(const NetworkTraffic& traffic, const NetworkScope& scope)
{
    return traffic.local == scope.local && (scope.processes.empty() || std::ranges::contains(scope.processes, traffic.process));
}

NetworkAmount amountOf(const NetworkTraffic& traffic) { return { traffic.bytes, traffic.udp ? traffic.packets : 0 }; }

// The most bytes in any second, whenever it starts.
class BusiestSecond
{
public:
    void add(const NetworkTraffic& traffic, int64_t second)
    {
        window_.push_back({ traffic.time, traffic.bytes });
        sum_ += traffic.bytes;
        while (window_[first_].time <= traffic.time - second) sum_ -= window_[first_++].bytes;
        if (first_ > kSpent) window_.erase(window_.begin(), window_.begin() + (ptrdiff_t)first_), first_ = 0;
        most_ = std::max(most_, sum_);
    }
    uint64_t most() const { return most_; }

private:
    static constexpr size_t kSpent = 4096;      // entries outside the second to keep before erasing them
    struct Entry { int64_t time; uint32_t bytes; };
    std::vector<Entry> window_;
    size_t first_ = 0;
    uint64_t sum_ = 0, most_ = 0;
};

struct Counting
{
    ProgramTraffic total;
    BusiestSecond received, sent;

    void add(const NetworkTraffic& traffic, int64_t second)
    {
        const NetworkAmount amount = amountOf(traffic);
        switch (traffic.direction)
        {
        case NetworkDirection::Received:
            (traffic.udp ? total.udpReceived : total.tcpReceived) += amount;
            received.add(traffic, second);
            break;
        case NetworkDirection::Sent:
            (traffic.udp ? total.udpSent : total.tcpSent) += amount;
            sent.add(traffic, second);
            break;
        case NetworkDirection::Resent:
            total.resent += amount;
            break;
        }
    }
    ProgramTraffic finish()
    {
        total.fastestReceived = (double)received.most();
        total.fastestSent = (double)sent.most();
        return total;
    }
};

// A steady pace is judged by tenths of a second: how many of them have to have at least one packet.
constexpr int kPartsPerSecond = 10;
constexpr int kPartsBefore = 20, kNeededBefore = 12;    // two seconds; a bad connection can have a gap in each
constexpr int kPartsAfter = 5, kNeededAfter = 3;

// Whether something arrived in at least `needed` of the `parts` that start at t0. `times` are sorted.
bool coversMost(std::span<const int64_t> times, int64_t t0, int64_t part, int parts, int needed)
{
    int covered = 0;
    auto at = std::ranges::lower_bound(times, t0);
    for (int i = 0; i < parts; ++i)
    {
        const int64_t end = t0 + (i + 1) * part;
        const auto next = std::ranges::lower_bound(at, times.end(), end);
        covered += next != at;
        at = next;
    }
    return covered >= needed;
}

// The gap that ends at times[i], if there is one.
std::optional<NetworkGap> gapBefore(const Trace& trace, std::span<const int64_t> times, size_t i)
{
    constexpr double kLeastMs = 150, kMostMs = 10'000;      // a longer one is a loading screen or another match
    constexpr int64_t kTimesUsual = 8;                      // how many times longer than usual it has to be
    const NetworkGap gap{ .t0 = times[i - 1], .t1 = times[i] };
    const double ms = trace.ms(gap.t1 - gap.t0);
    if (ms < kLeastMs || ms > kMostMs) return std::nullopt;
    const int64_t part = trace.frequency / kPartsPerSecond;
    const int64_t since = gap.t0 - kPartsBefore * part;
    if (!coversMost(times.first(i), since + 1, part, kPartsBefore, kNeededBefore) || !coversMost(times.subspan(i), gap.t1, part, kPartsAfter, kNeededAfter)) return std::nullopt;

    std::vector<int64_t> between;
    for (size_t j = i - 1; j > 0 && times[j - 1] > since; --j) between.push_back(times[j] - times[j - 1]);
    const auto middle = between.begin() + (ptrdiff_t)(between.size() / 2);
    std::ranges::nth_element(between, middle);
    if (gap.t1 - gap.t0 < kTimesUsual * *middle) return std::nullopt;
    NetworkGap found = gap;
    found.usual = *middle;
    return found;
}

std::vector<TrafficBurst> burstsOf(const Trace& trace, auto&& counts)
{
    const int64_t apart = trace.frequency / 10, piece = trace.frequency / 1000;    // piece: length given to each arrival
    std::vector<TrafficBurst> bursts;
    std::map<uint32_t, uint64_t> bytes;     // by program, of the last burst
    auto finish = [&]
    {
        if (!bytes.empty()) bursts.back().process = std::ranges::max_element(bytes, {}, [](const auto& entry) { return entry.second; })->first;
        bytes.clear();
    };
    for (const NetworkTraffic& t : trace.network.traffic)
    {
        if (t.local || t.direction != NetworkDirection::Received || !counts(t.process)) continue;
        if (bursts.empty() || t.time - bursts.back().t1 >= apart)
        {
            finish();
            bursts.push_back({ .t0 = t.time });
        }
        bursts.back().t1 = t.time + piece;
        bursts.back().bytes += t.bytes;
        bytes[t.process] += t.bytes;
    }
    finish();
    return bursts;
}
}

double networkSeconds(const Trace& trace, const NetworkScope& scope)
{
    const int64_t t0 = std::max({ trace.network.t0, trace.start, scope.t0 }), t1 = std::min({ trace.network.t1, trace.end, scope.t1 });
    return trace.network.recorded && t1 > t0 ? (double)(t1 - t0) / (double)trace.frequency : 0;
}

std::vector<ProgramTraffic> trafficByProgram(const Trace& trace, const NetworkScope& scope, std::stop_token stop)
{
    std::map<uint32_t, Counting> programs;
    size_t seen = 0;
    for (const NetworkTraffic& traffic : within(trace, scope.t0, scope.t1))
    {
        if (++seen % kStopCheckEvery == 0 && stop.stop_requested()) break;
        if (belongs(traffic, scope)) programs[traffic.process].add(traffic, trace.frequency);
    }
    std::vector<ProgramTraffic> list;
    for (auto& [process, counting] : programs)
    {
        list.push_back(counting.finish());
        list.back().process = process;
    }
    std::ranges::stable_sort(list, std::greater{}, &ProgramTraffic::bytes);
    return list;
}

ProgramTraffic trafficOf(const Trace& trace, const NetworkScope& scope)
{
    Counting all;
    for (const NetworkTraffic& traffic : within(trace, scope.t0, scope.t1))
        if (belongs(traffic, scope)) all.add(traffic, trace.frequency);
    return all.finish();
}

std::vector<TrafficPoint> trafficOverTime(const Trace& trace, const NetworkScope& scope, size_t points)
{
    std::vector<TrafficPoint> result(points);
    const double length = (double)scope.t1 - (double)scope.t0;
    if (!points || !(length > 0)) return result;
    for (const NetworkTraffic& traffic : within(trace, scope.t0, scope.t1))
    {
        if (!belongs(traffic, scope) || traffic.direction == NetworkDirection::Resent) continue;
        const auto at = std::min(points - 1, (size_t)((double)(traffic.time - scope.t0) / length * (double)points));
        (traffic.direction == NetworkDirection::Sent ? result[at].sent : result[at].received) += amountOf(traffic);
    }
    return result;
}

IncomingPace incomingPace(const Trace& trace, uint32_t process, bool local)
{
    IncomingPace pace;
    const Network& network = trace.network;
    pace.incomplete = network.recorded && (network.lost || !trace.complete());
    std::vector<int64_t> times;
    uint64_t packets = 0;
    for (const NetworkTraffic& t : network.traffic)
        if (t.process == process && t.udp && t.direction == NetworkDirection::Received && t.local == local) times.push_back(t.time), packets += t.packets;
    if (const double seconds = networkSeconds(trace, {}); seconds > 0) pace.packetsPerSecond = (double)packets / seconds;

    // Two seconds in a row are enough: the game may have been online only for a part of the capture.
    const int64_t part = trace.frequency / kPartsPerSecond;
    for (size_t i = 0; i < times.size() && !pace.steady;)
    {
        pace.steady = coversMost(std::span(times).subspan(i), times[i], part, kPartsBefore, kNeededBefore);
        i = std::max(i + 1, (size_t)(std::ranges::lower_bound(times, times[i] + kPartsBefore / 2 * part) - times.begin()));
    }
    if (pace.incomplete || !pace.steady) return pace;
    for (size_t i = 1; i < times.size(); ++i)
    {
        std::optional<NetworkGap> gap = gapBefore(trace, times, i);
        if (!gap) continue;
        for (const NetworkTraffic& t : within(trace, gap->t0 + 1, gap->t1))
        {
            if (t.local != local) continue;
            if (t.process == process && t.direction == NetworkDirection::Sent && t.time > gap->t0 + gap->usual) gap->sentMeanwhile += t.packets;
            if (t.process != process && t.direction == NetworkDirection::Received) gap->othersReceived += t.bytes;
        }
        pace.gaps.push_back(*gap);
    }
    return pace;
}

std::vector<TrafficBurst> receivedBy(const Trace& trace, uint32_t process)
{
    return burstsOf(trace, [process](uint32_t p) { return p == process; });
}
std::vector<TrafficBurst> receivedByOthers(const Trace& trace, uint32_t process)
{
    return burstsOf(trace, [process](uint32_t p) { return p != process; });
}

std::string rateText(double bytesPerSecond)
{
    constexpr double kKilo = 1024, kMega = 1024 * 1024;
    if (bytesPerSecond >= 100 * kMega) return std::format("{:.0f} MB/s", bytesPerSecond / kMega);
    if (bytesPerSecond >= kMega) return std::format("{:.1f} MB/s", bytesPerSecond / kMega);
    if (bytesPerSecond >= 10 * kKilo) return std::format("{:.0f} KB/s", bytesPerSecond / kKilo);
    if (bytesPerSecond >= kKilo) return std::format("{:.1f} KB/s", bytesPerSecond / kKilo);
    return bytesPerSecond > 0 ? std::format("{:.0f} B/s", std::max(bytesPerSecond, 1.0)) : std::string("0");
}
}

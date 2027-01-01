#include "analysis/lane_index.h"
#include "analysis/cpu_usage.h"

#include <algorithm>
#include <bit>
#include <numeric>
#include <tuple>

namespace kprof
{
namespace
{
// Large nodes would have to be opened more often at the edge of each pixel. With 4 and 4 the tree takes 16 bytes per
// interval.
constexpr size_t kLeaf = 4;
constexpr size_t kFan = 4;

enum class Step { Skip, Open, Stop };

// Time becomes unsigned while keeping its order: cells are then absolute, the same in every
// lane, and no arithmetic overflows.
uint64_t biased(int64_t t) { return (uint64_t)t ^ (1ull << 63); }
uint64_t cellStart(uint64_t t, uint64_t cell) { return t - t % cell; }
uint64_t cellEnd(uint64_t t, uint64_t cell)
{
    uint64_t start = cellStart(t, cell);
    return start > UINT64_MAX - cell ? UINT64_MAX : start + cell;
}
uint64_t length(int64_t t0, int64_t t1) { return (uint64_t)t1 - (uint64_t)t0; }

// One pixel in whole ticks, rounded down to 8 steps per octave: a rounding error in
// ticksPerPixel almost never changes the grouping.
uint64_t cellSize(double ticksPerPixel)
{
    constexpr double kMax = 4611686018427387904.0;  // 2^62
    if (!(ticksPerPixel > 1)) return 1;             // NaN too
    uint64_t ticks = (uint64_t)std::min(ticksPerPixel, kMax);
    int shift = std::max(0, (int)std::bit_width(ticks) - 4);
    return ticks >> shift << shift;
}

// A zero-length interval belongs to the range that contains its instant.
bool touches(int64_t t0, int64_t t1, TickRange range)
{
    return t0 < range.t1 && (t1 > range.t0 || t0 >= range.t0);
}
}

LaneIndex::Node LaneIndex::summarize(const LaneInterval& interval)
{
    int64_t ticks = interval.t1 - interval.t0;
    bool active = interval.state == LaneState::Active, ready = interval.state == LaneState::Ready;
    return { interval.t0, interval.t1, active ? ticks : 0, ready ? ticks : 0, active || ready ? ticks : 0,
        interval.item, interval.state };
}

void LaneIndex::append(Node& node, const Node& next)
{
    // Without branches: which one is longer is unpredictable, and this code runs the most.
    const bool longer = next.longest > node.longest;
    node.t1 = next.t1;
    node.active += next.active;
    node.ready += next.ready;
    node.longest = longer ? next.longest : node.longest;
    node.item = longer ? next.item : node.item;
    node.state = longer ? next.state : node.state;
}

LaneIndex::LaneIndex(std::vector<LaneInterval> intervals)
{
    std::ranges::stable_sort(intervals, {}, &LaneInterval::t0);
    int64_t end = INT64_MIN;
    for (LaneInterval& interval : intervals)
    {
        interval.t0 = std::max(interval.t0, end);
        interval.t1 = end = std::max(interval.t1, interval.t0);
    }
    count_ = intervals.size();
    source_ = Owned{ std::move(intervals) };
    build();
}

LaneIndex::LaneIndex(Source source, std::vector<uint32_t> order)
    : source_(std::move(source)), order_(std::move(order)), count_(order_.size())
{
    build();
}

template <class S>
bool LaneIndex::buildLeaves(const S& source)
{
    int64_t end = INT64_MIN;
    for (size_t position = 0; position < count_; ++position)
    {
        LaneInterval interval = read(source, position);
        if (interval.t0 < end || interval.t1 < interval.t0) return false;
        end = interval.t1;
        Node node = summarize(interval);
        if (position % kLeaf == 0) nodes_.push_back(node);
        else append(nodes_.back(), node);
    }
    return true;
}

void LaneIndex::build()
{
    if (!count_) return;
    size_t leaves = (count_ + kLeaf - 1) / kLeaf;
    nodes_.reserve(leaves + leaves / (kFan - 1) + 32);
    if (!std::visit([this](const auto& source) { return buildLeaves(source); }, source_))
    {
        // A damaged trace can contain overlaps: pay for a corrected copy.
        std::vector<LaneInterval> intervals(count_);
        for (size_t i = 0; i < count_; ++i) intervals[i] = interval(i);
        *this = LaneIndex(std::move(intervals));
        return;
    }

    levels_.push_back({ 0, leaves });
    while (levels_.back().count > 1)
    {
        Level below = levels_.back();
        levels_.push_back({ nodes_.size(), (below.count + kFan - 1) / kFan });
        for (size_t i = 0; i < below.count; ++i)
        {
            Node node = nodes_[below.begin + i];
            if (i % kFan == 0) nodes_.push_back(node);
            else append(nodes_.back(), node);
        }
    }
}

// In-order traversal without a stack. onNode(node, first position, count) decides whether to go
// down; onInterval(position) returns false to finish.
template <class OnNode, class OnInterval>
void LaneIndex::walk(OnNode&& onNode, OnInterval&& onInterval) const
{
    if (!count_) return;
    size_t level = levels_.size() - 1, i = 0;
    size_t covered = kLeaf;         // intervals per node at this level
    for (size_t n = 0; n < level; ++n) covered *= kFan;
    for (;;)
    {
        const size_t first = i * covered;
        Step step = onNode(nodes_[levels_[level].begin + i], first, std::min(covered, count_ - first));
        if (step == Step::Stop) return;
        if (step == Step::Open)
        {
            if (level)
            {
                --level;
                covered /= kFan;
                i *= kFan;
                continue;
            }
            for (size_t position = first, end = std::min(first + kLeaf, count_); position < end; ++position)
                if (!onInterval(position)) return;
        }
        if (++i >= levels_[level].count) return;
        // Only one level up: going higher would nearly always mean coming back down.
        if (i % kFan == 0 && level + 1 < levels_.size())
        {
            ++level;
            i /= kFan;
            covered *= kFan;
        }
    }
}

TickRange LaneIndex::extent() const
{
    if (!count_) return { 0, 0 };
    return { nodes_.back().t0, nodes_.back().t1 };
}

LaneInterval LaneIndex::interval(size_t position) const
{
    return std::visit([&](const auto& source) { return read(source, position); }, source_);
}

size_t LaneIndex::firstEndingAfter(int64_t time) const
{
    size_t found = count_;
    walk([&](const Node& node, size_t, size_t) { return node.t1 > time ? Step::Open : Step::Skip; }, [&](size_t position)
    {
        if (interval(position).t1 <= time) return true;
        found = position;
        return false;
    });
    return found;
}

std::optional<LaneInterval> LaneIndex::at(int64_t time) const
{
    size_t position = firstEndingAfter(time);
    if (position == count_) return {};
    LaneInterval found = interval(position);
    if (found.t0 > time) return {};
    return found;
}

void LaneIndex::query(TickRange range, double ticksPerPixel, std::vector<LaneSpan>& out) const
{
    out.clear();
    if (!count_ || range.t0 >= range.t1) return;

    // Anything shorter than a cell is grouped by the absolute cell it starts in. A node shorter
    // than a cell is not opened: it goes whole into its cell. Neither cells nor nodes depend on
    // the range, so the groups do not either.
    const uint64_t cell = cellSize(ticksPerPixel);
    // Start one cell early and stop at the end of the last one: groups at the edges are then
    // complete and do not change as they enter or leave the view.
    uint64_t from = cellStart(biased(range.t0), cell);
    from = from >= cell ? from - cell : 0;
    const uint64_t to = cellEnd(biased(range.t1) - 1, cell);

    std::visit([&](const auto& source) { collect(source, range, cell, from, to, out); }, source_);
}

template <class S>
void LaneIndex::collect(const S& source, TickRange range, uint64_t cell, uint64_t from, uint64_t to, std::vector<LaneSpan>& out) const
{
    Node group{};
    size_t groupFirst = 0, groupCount = 0;
    uint64_t groupEnd = 0;          // 0 = no open group
    uint64_t lastEnd = 0;
    auto emit = [&](const Node& node, size_t first, size_t count)
    {
        // A group ending right where the range starts is visible only if its last interval has no length.
        const bool lastInstant = count > 1 && node.t1 == range.t0 && interval(first + count - 1).t0 == range.t0;
        if (lastInstant || touches(node.t0, node.t1, range))
            out.push_back({ node.t0, node.t1, node.active, node.ready, (uint32_t)first, (uint32_t)count, node.item, node.state });
    };
    auto flush = [&]
    {
        if (groupEnd) emit(group, groupFirst, groupCount);
        groupEnd = 0;
    };
    auto open = [&](const Node& node, size_t first, size_t count)
    {
        flush();
        group = node;
        groupFirst = first;
        groupCount = count;
        // It is almost always the next cell, which saves a division.
        const uint64_t start = biased(node.t0);
        groupEnd = lastEnd && start - lastEnd < cell && lastEnd <= UINT64_MAX - cell ? lastEnd + cell : cellEnd(start, cell);
        lastEnd = groupEnd;
    };

    // Staying in the same group is the most common case, so it is checked first.
    walk([&] [[msvc::forceinline]] (const Node& node, size_t first, size_t count)
    {
        const uint64_t start = biased(node.t0);
        const bool fits = length(node.t0, node.t1) < cell;
        if (fits && start < groupEnd)
        {
            append(group, node);
            groupCount += count;
            return Step::Skip;
        }
        if (biased(node.t1) < from) return Step::Skip;
        if (start >= to) return Step::Stop;
        if (!fits) return Step::Open;
        open(node, first, count);
        return Step::Skip;
    }, [&] [[msvc::forceinline]] (size_t position)
    {
        const Node node = summarize(read(source, position));
        const uint64_t start = biased(node.t0);
        const bool fits = length(node.t0, node.t1) < cell;
        if (fits && start < groupEnd)
        {
            append(group, node);
            ++groupCount;
            return true;
        }
        if (start >= to) return false;
        if (fits)
        {
            open(node, position, 1);
            return true;
        }
        flush();
        emit(node, position, 1);
        return true;
    });
    flush();
}

LaneStats LaneIndex::stats(TickRange range) const
{
    LaneStats result;
    if (range.t0 >= range.t1) return result;
    auto add = [&](const Node& node, size_t count)
    {
        result.active += node.active;
        result.ready += node.ready;
        result.count += (uint32_t)count;
        if (node.longest <= result.longest) return;
        result.longest = node.longest;
        result.item = node.item;
    };
    walk([&](const Node& node, size_t, size_t count)
    {
        if (node.t1 < range.t0) return Step::Skip;
        if (node.t0 >= range.t1) return Step::Stop;
        // With t1 == range.t1, its last interval could have no length and be already outside.
        if (node.t0 < range.t0 || node.t1 >= range.t1) return Step::Open;
        add(node, count);
        return Step::Skip;
    }, [&](size_t position)
    {
        LaneInterval current = interval(position);
        if (current.t0 >= range.t1) return false;
        if (!touches(current.t0, current.t1, range)) return true;
        current.t0 = std::max(current.t0, range.t0);
        current.t1 = std::min(current.t1, range.t1);
        add(summarize(current), 1);
        return true;
    });
    return result;
}

ThreadGap threadGap(const Trace& trace, uint32_t thread, size_t position)
{
    std::span<const uint32_t> own = trace.schedule.ofThread(thread);
    if (own.empty() || thread >= trace.threads.size()) return {};
    const Run* previous = position ? &trace.schedule.runs[own[position - 1]] : nullptr;
    const Run* next = position < own.size() ? &trace.schedule.runs[own[position]] : nullptr;

    // At both ends, the thread only exists from its creation until its exit.
    ThreadGap gap;
    gap.t0 = previous ? previous->t1 : std::min(next->t0, std::max(trace.threads[thread].t0, trace.start));
    gap.t1 = next ? next->t0 : std::max(previous->t1, std::min(trace.threads[thread].t1, trace.end));

    if (next && next->wake < trace.schedule.wakes.size())
    {
        // The wake can arrive before the thread has finished leaving the CPU.
        gap.ready = std::max(gap.t0, std::min(trace.schedule.wakes[next->wake].time, gap.t1));
        return gap;
    }
    const RunEnd reason = previous ? previous->end : RunEnd::Unknown;
    if (!next && reason == RunEnd::Terminated) gap.t1 = gap.t0;
    gap.ready = leftReady(reason) ? gap.t0 : gap.t1;
    if (reason != RunEnd::Waiting) gap.before = LaneState::Unknown;
    return gap;
}

// Each run provides three keys: 3k = before being ready, 3k + 1 = ready, 3k + 2 = the run.
LaneInterval LaneIndex::ThreadStates::read(uint32_t key) const
{
    std::span<const uint32_t> own = trace->schedule.ofThread(thread);
    const size_t position = key / 3;
    const uint32_t item = own[std::min(position, own.size() - 1)];
    if (key % 3 == 2) return { trace->schedule.runs[item].t0, trace->schedule.runs[item].t1, item, LaneState::Active };
    ThreadGap gap = threadGap(*trace, thread, position);
    if (key % 3 == 1) return { gap.ready, gap.t1, item, LaneState::Ready };
    return { gap.t0, gap.ready, item, gap.before };
}

LaneIndex cpuLane(const Trace& trace, uint32_t cpu)
{
    std::span<const Run> runs = trace.schedule.ofCpu(cpu);
    if (runs.empty()) return {};
    std::vector<bool> idle(trace.threads.size());
    for (size_t i = 0; i < idle.size(); ++i)
        idle[i] = trace.threads[i].process < trace.processes.size() && trace.processes[trace.threads[i].process].pid == kIdlePid;

    std::vector<uint32_t> order;
    order.reserve(runs.size());
    const uint32_t first = trace.schedule.cpuOffsets[cpu];
    for (uint32_t i = 0; i < runs.size(); ++i)
        if (runs[i].thread >= idle.size() || !idle[runs[i].thread]) order.push_back(first + i);
    return LaneIndex(LaneIndex::Records<Run>{ trace.schedule.runs.data() }, std::move(order));
}

LaneIndex threadLane(const Trace& trace, uint32_t thread)
{
    const size_t runs = trace.schedule.ofThread(thread).size();
    if (!runs || thread >= trace.threads.size()) return {};
    std::vector<uint32_t> order;
    order.reserve(runs * 3 + 1);
    for (size_t k = 0; k <= runs; ++k)
    {
        ThreadGap gap = threadGap(trace, thread, k);
        if (gap.ready > gap.t0) order.push_back((uint32_t)k * 3);
        if (gap.t1 > gap.ready) order.push_back((uint32_t)k * 3 + 1);
        if (k < runs) order.push_back((uint32_t)k * 3 + 2);
    }
    return LaneIndex(LaneIndex::ThreadStates{ &trace, thread }, std::move(order));
}

std::vector<std::vector<LaneIndex>> interruptLanes(const Trace& trace)
{
    const std::vector<Interrupt>& all = trace.interrupts;
    std::vector<uint32_t> order(all.size());
    std::iota(order.begin(), order.end(), 0);
    // With the same start, the one containing the other goes first.
    std::ranges::sort(order, [&](uint32_t a, uint32_t b)
    {
        return std::tie(all[a].cpu, all[a].t0, all[b].t1, a) < std::tie(all[b].cpu, all[b].t0, all[a].t1, b);
    });

    std::vector<std::vector<LaneIndex>> lanes(trace.cpus);
    for (size_t begin = 0, end = 0; begin < order.size(); begin = end)
    {
        const uint32_t cpu = all[order[begin]].cpu;
        std::vector<std::vector<uint32_t>> rows;
        for (end = begin; end < order.size() && all[order[end]].cpu == cpu; ++end)
        {
            // With perfect nesting, the first free level is the depth. With partial overlaps (damaged trace), this
            // still avoids drawing one on top of another.
            size_t depth = 0;
            while (depth < rows.size() && all[rows[depth].back()].t1 > all[order[end]].t0) ++depth;
            if (depth == rows.size()) rows.emplace_back();
            rows[depth].push_back(order[end]);
        }
        if (lanes.size() <= cpu) lanes.resize((size_t)cpu + 1);
        for (std::vector<uint32_t>& row : rows)
            lanes[cpu].push_back(LaneIndex(LaneIndex::Records<Interrupt>{ all.data() }, std::move(row)));
    }
    return lanes;
}

std::vector<LaneIndex> gpuLanes(const Trace& trace)
{
    // Copied because their overlaps have to be trimmed: with an estimated t0, two packets can overlap.
    std::vector<std::vector<LaneInterval>> packets(trace.graphics.engines.size());
    for (uint32_t i = 0; i < trace.graphics.packets.size(); ++i)
    {
        const GpuPacket& packet = trace.graphics.packets[i];
        if (packet.engine < packets.size() && packet.t0 && packet.t1) packets[packet.engine].push_back({ packet.t0, packet.t1, i });
    }
    std::vector<LaneIndex> lanes;
    lanes.reserve(packets.size());
    for (auto& intervals : packets) lanes.emplace_back(std::move(intervals));
    return lanes;
}

std::vector<FrameLane> frameLanes(const Trace& trace)
{
    std::vector<FrameLane> lanes;
    std::vector<std::vector<LaneInterval>> intervals;
    for (uint32_t i = 0; i < trace.graphics.frames.size(); ++i)
    {
        const GameFrame& frame = trace.graphics.frames[i];
        int64_t t0 = frame.cpuStart ? frame.cpuStart : frame.presentStart;
        int64_t t1 = frame.presentEnd ? frame.presentEnd : frame.presentStart;
        if (!t0 || !t1) continue;
        // There are only a few swap chains, so a linear search is enough.
        size_t lane = 0;
        while (lane < lanes.size() && (lanes[lane].process != frame.process || lanes[lane].swapChain != frame.swapChain)) ++lane;
        if (lane == lanes.size())
        {
            lanes.push_back({ .process = frame.process, .swapChain = frame.swapChain });
            intervals.emplace_back();
        }
        intervals[lane].push_back({ t0, t1, i });
    }
    for (size_t i = 0; i < lanes.size(); ++i) lanes[i].lane = LaneIndex(std::move(intervals[i]));
    return lanes;
}
}

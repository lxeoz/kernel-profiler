#pragma once
#include "model/trace.h"
#include <optional>
#include <variant>

// Level of detail for timelines: the cost of drawing depends on the pixels and not on the number of events.
namespace kprof
{
// Half open: [t0, t1).
struct TickRange
{
    int64_t t0 = INT64_MIN, t1 = INT64_MAX;
};

enum class LaneState : uint8_t { Active, Ready, Waiting, Unknown };

struct LaneInterval
{
    int64_t t0 = 0, t1 = 0;
    uint32_t item = kNoIndex;       // its meaning depends on the lane: see each builder
    LaneState state = LaneState::Active;
};

// What to draw: one interval (count == 1) or several in a row, each smaller than a pixel.
struct LaneSpan
{
    int64_t t0 = 0, t1 = 0;         // real bounds; draw at least one pixel
    int64_t active = 0, ready = 0;  // ticks in each state; the rest is waiting or gaps
    uint32_t first = 0, count = 0;  // lane positions it covers
    uint32_t item = kNoIndex;       // the longest; waits only count when there is nothing else
    LaneState state = LaneState::Active;

    double activeRatio() const { return t1 > t0 ? (double)active / (double)(t1 - t0) : 1; }
};

struct LaneStats
{
    int64_t active = 0, ready = 0;  // clipped to the range
    uint32_t count = 0;             // intervals touching the range, waits included
    int64_t longest = 0;            // ticks inside the range of the longest active or ready one
    uint32_t item = kNoIndex;       // which one it is
};

// Sorted, non-overlapping intervals plus a tree of summaries. To save memory it reads most data from the trace, which
// must outlive the index and must not move or change.
class LaneIndex
{
public:
    LaneIndex() = default;
    // From any intervals. It sorts them and trims overlaps: the one that started first wins.
    explicit LaneIndex(std::vector<LaneInterval> intervals);

    size_t size() const { return count_; }                  // intervals
    bool empty() const { return !count_; }
    TickRange extent() const;                               // {0, 0} if empty
    LaneInterval interval(size_t position) const;           // position < size()
    size_t firstEndingAfter(int64_t time) const;            // size() if there is none
    std::optional<LaneInterval> at(int64_t time) const;     // the one containing that instant

    // Replaces the contents of out with whatever touches the range, in order and without overlaps.
    // Grouping depends on ticksPerPixel and not on the range. To avoid flicker while panning, pass the same value
    // instead of recomputing it.
    void query(TickRange range, double ticksPerPixel, std::vector<LaneSpan>& out) const;
    LaneStats stats(TickRange range) const;

private:
    friend LaneIndex cpuLane(const Trace&, uint32_t);
    friend LaneIndex threadLane(const Trace&, uint32_t);
    friend std::vector<std::vector<LaneIndex>> interruptLanes(const Trace&);

    struct Node
    {
        int64_t t0, t1;
        int64_t active, ready;
        int64_t longest;
        uint32_t item;
        LaneState state;
    };
    struct Level { size_t begin = 0, count = 0; };

    // Where each interval comes from, given its key in order_.
    template <class Record> struct Records
    {
        const Record* data;
        LaneInterval read(uint32_t key) const { return { data[key].t0, data[key].t1, key, LaneState::Active }; }
    };
    struct ThreadStates
    {
        const Trace* trace;
        uint32_t thread;
        LaneInterval read(uint32_t key) const;
    };
    struct Owned
    {
        std::vector<LaneInterval> intervals;
        LaneInterval read(uint32_t key) const { return intervals[key]; }
    };
    using Source = std::variant<Owned, Records<Run>, Records<Interrupt>, ThreadStates>;

    LaneIndex(Source source, std::vector<uint32_t> order);
    void build();
    template <class S> bool buildLeaves(const S& source);
    template <class S> LaneInterval read(const S& source, size_t position) const
    {
        return source.read(order_.empty() ? (uint32_t)position : order_[position]);
    }
    template <class S> void collect(const S& source, TickRange range, uint64_t cell, uint64_t from, uint64_t to,
        std::vector<LaneSpan>& out) const;
    template <class OnNode, class OnInterval> void walk(OnNode&& onNode, OnInterval&& onInterval) const;

    static Node summarize(const LaneInterval& interval);
    static void append(Node& node, const Node& next);

    Source source_;
    std::vector<uint32_t> order_;   // empty = consecutive keys
    size_t count_ = 0;
    std::vector<Node> nodes_;       // one level after another, from the leaves to the root
    std::vector<Level> levels_;
};

// The gap before a run of a thread: waiting until ready, then ready without a CPU.
struct ThreadGap
{
    int64_t t0 = 0, ready = 0, t1 = 0;
    LaneState before = LaneState::Waiting;  // state during [t0, ready): Waiting or Unknown
};
// position goes from 0 (before the first run) to ofThread(thread).size() (after the last one).
// Empty if the thread never ran.
ThreadGap threadGap(const Trace& trace, uint32_t thread, size_t position);

// item = index in Schedule::runs. The Idle thread is left out: its time shows as a gap.
LaneIndex cpuLane(const Trace& trace, uint32_t cpu);
// item = index in Schedule::runs of the run itself or, in a gap, of the run that follows, whose wake and stack explain
// it; after the last run, the last run.
LaneIndex threadLane(const Trace& trace, uint32_t thread);
// [cpu][depth]. An ISR can interrupt a DPC or another ISR, so each nesting level has a lane. Level 0 covers all the time
// spent in interrupts. item = index in Trace::interrupts.
std::vector<std::vector<LaneIndex>> interruptLanes(const Trace& trace);
// One per Graphics::engines. item = index in Graphics::packets.
std::vector<LaneIndex> gpuLanes(const Trace& trace);

struct FrameLane
{
    uint32_t process = 0;
    uint64_t swapChain = 0;
    LaneIndex lane;                 // from one Present to the next; item = index in Graphics::frames
};
// One per swap chain, because frames of different chains can overlap. In order of appearance.
std::vector<FrameLane> frameLanes(const Trace& trace);
}

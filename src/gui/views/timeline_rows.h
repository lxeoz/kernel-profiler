#pragma once
#include "gui/views/timeline_data.h"

// Which lanes there are and the position of each one, from top to bottom.
namespace kprof::gui::timeline
{
enum class Group : uint8_t { Gpu, Memory, Storage, Network, Sound, Cpus, Threads, Involved, Count };
enum class RowKind : uint8_t { Header, Engine, Disk, Faults, Received, OthersReceived, Cpu, Thread, More,
    Memory, ProgramMemory, VideoMemory, MovedOut, Speed, Parked, CardSpeed, CardPower,       // plots
    Limits, SoundCuts };

struct Row
{
    RowKind kind = RowKind::Header;
    Group group = Group::Gpu;
    uint32_t index = 0;             // engine, CPU, thread or graphics card; in More, how many are folded
    const LaneIndex* lane = nullptr;
    const LaneIndex* pipelines = nullptr;   // drawn along the top edge of a thread
    // For the rows that show a value over time instead of a lane: the values, the limit if there is one, and the top of the scale.
    const StepSeries* plot = nullptr;
    const StepSeries* limit = nullptr;
    uint64_t top = 1;
    bool presents = false;
    float y = 0, height = 0;        // from the top of the scrolling area
};

struct RowOptions
{
    std::array<bool, (size_t)Group::Count> collapsed{};
    bool allThreads = false;        // also the quiet ones
};

class RowList
{
public:
    // process and involved may be null while they are calculated. keep: threads that are shown even if
    // they are quiet.
    void build(const SystemLanes& system, const ProcessLanes* process, const std::vector<ThreadLane>* involved,
        std::span<const uint32_t> keep, const RowOptions& options);

    const std::vector<Row>& rows() const { return rows_; }
    float height() const { return height_; }
    const Row* at(float y) const;                       // nullptr between rows
    const Row* thread(uint32_t index) const { return find(RowKind::Thread, index); }
    const Row* cpu(uint32_t index) const { return find(RowKind::Cpu, index); }

private:
    Row& addPlot(RowKind kind, Group group, const StepSeries& values, uint64_t top);
    const Row* find(RowKind kind, uint32_t index) const;
    Row& add(RowKind kind, Group group, float height);

    std::vector<Row> rows_;
    float height_ = 0;
};
}

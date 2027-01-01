#include "gui/views/timeline_rows.h"
#include "gui/theme.h"

#include <algorithm>
#include <cmath>

namespace kprof::gui::timeline
{
namespace
{
constexpr float kHeaderHeight = 24, kLaneHeight = 20, kThreadHeight = 21, kPlotHeight = 28, kGap = 2, kGroupGap = 10, kHeaderGap = 4;
}

Row& RowList::add(RowKind kind, Group group, float height)
{
    if (kind == RowKind::Header && !rows_.empty()) height_ += std::round(px(kGroupGap));
    Row& row = rows_.emplace_back();
    row.kind = kind;
    row.group = group;
    row.y = height_;
    row.height = std::round(px(height));
    height_ += row.height + std::round(px(kind == RowKind::Header ? kHeaderGap : kGap));
    return row;
}

Row& RowList::addPlot(RowKind kind, Group group, const StepSeries& values, uint64_t top)
{
    Row& row = add(kind, group, kPlotHeight);
    row.plot = &values;
    row.top = std::max<uint64_t>(top, 1);
    return row;
}

void RowList::build(const SystemLanes& system, const ProcessLanes* process, const std::vector<ThreadLane>* involved,
    std::span<const uint32_t> keep, const RowOptions& options)
{
    rows_.clear();
    height_ = 0;
    auto open = [&](Group group) {
        add(RowKind::Header, group, kHeaderHeight);
        return !options.collapsed[(size_t)group];
    };
    auto addThread = [&](Group group, const ThreadLane& lane) {
        Row& row = add(RowKind::Thread, group, kThreadHeight);
        row.index = lane.thread;
        row.lane = &lane.lane;
        row.presents = lane.presents;
        if (!lane.pipelines.empty()) row.pipelines = &lane.pipelines;
    };

    // Engines that were never used are left out.
    if ((!system.cards.empty() || std::ranges::any_of(system.engines, [](const LaneIndex& e) { return !e.empty(); })) && open(Group::Gpu))
    {
        for (uint32_t i = 0; i < system.engines.size(); ++i)
        {
            if (system.engines[i].empty()) continue;
            Row& row = add(RowKind::Engine, Group::Gpu, kLaneHeight);
            row.index = i;
            row.lane = &system.engines[i];
        }
        for (uint32_t i = 0; i < system.cards.size(); ++i)
        {
            addPlot(RowKind::CardSpeed, Group::Gpu, system.cards[i].core, system.cards[i].mostCore).index = i;
            // The power can go slightly over the limit of the card, so the top of the scale is a bit higher.
            if (const uint64_t most = system.cards[i].power.extremes().most) addPlot(RowKind::CardPower, Group::Gpu, system.cards[i].power, std::max<uint64_t>(most, 100)).index = i;
        }
    }

    const bool ownMemory = process && process->memory.inRam.extremes().most, video = process && !process->video.empty();
    if ((!system.memory.empty() || ownMemory || video) && open(Group::Memory))
    {
        if (!system.memory.empty()) addPlot(RowKind::Memory, Group::Memory, system.memory, system.totalMemory).limit = &system.memoryLimit;
        // The memory of a program has its own scale, because its changes would not be visible on the scale of the whole PC.
        if (ownMemory) addPlot(RowKind::ProgramMemory, Group::Memory, process->memory.inRam, process->memory.inRam.extremes().most);
        for (uint32_t i = 0; video && i < process->video.size(); ++i)
        {
            const VideoMemorySeries& card = process->video[i];
            Row& row = addPlot(RowKind::VideoMemory, Group::Memory, card.used, std::max(card.used.extremes().most, card.budget.extremes().most));
            row.index = i;
            if (!card.budget.empty()) row.limit = &card.budget;
            if (const uint64_t most = card.movedOut.extremes().most) addPlot(RowKind::MovedOut, Group::Memory, card.movedOut, most).index = i;
        }
    }

    if ((!system.disk.empty() || !system.faults.empty()) && open(Group::Storage))
    {
        if (!system.disk.empty()) add(RowKind::Disk, Group::Storage, kLaneHeight).lane = &system.disk;
        if (!system.faults.empty()) add(RowKind::Faults, Group::Storage, kLaneHeight).lane = &system.faults;
    }

    if (process && (!process->receivedLane.empty() || !process->othersReceivedLane.empty()) && open(Group::Network))
    {
        if (!process->receivedLane.empty()) add(RowKind::Received, Group::Network, kLaneHeight).lane = &process->receivedLane;
        if (!process->othersReceivedLane.empty()) add(RowKind::OthersReceived, Group::Network, kLaneHeight).lane = &process->othersReceivedLane;
    }

    if (system.sound && open(Group::Sound)) add(RowKind::SoundCuts, Group::Sound, kLaneHeight).lane = &system.cuts;

    if (!system.cpus.empty() && open(Group::Cpus))
    {
        const ProcessorSeries& processor = system.processor;
        if (!processor.speed.empty()) addPlot(RowKind::Speed, Group::Cpus, processor.speed, std::max<uint64_t>(processor.speed.extremes().most, 100));
        if (!system.limits.empty()) add(RowKind::Limits, Group::Cpus, kLaneHeight).lane = &system.limits;
        if (processor.parked.extremes().most) addPlot(RowKind::Parked, Group::Cpus, processor.parked, system.cpus.size());
        for (uint32_t i = 0; i < system.cpus.size(); ++i)
        {
            Row& row = add(RowKind::Cpu, Group::Cpus, kLaneHeight);
            row.index = i;
            row.lane = &system.cpus[i];
        }
    }

    if (involved && !involved->empty() && open(Group::Involved))
        for (const ThreadLane& lane : *involved) addThread(Group::Involved, lane);

    if (process && !process->threads.empty() && open(Group::Threads))
    {
        uint32_t folded = 0;
        for (size_t i = 0; i < process->threads.size(); ++i)
        {
            const ThreadLane& lane = process->threads[i];
            const bool quiet = i >= process->relevant;
            if (quiet && !options.allThreads && !std::ranges::contains(keep, lane.thread)) ++folded;
            else addThread(Group::Threads, lane);
        }
        if (process->relevant < process->threads.size())
            add(RowKind::More, Group::Threads, kThreadHeight).index = folded;
    }
}

const Row* RowList::at(float y) const
{
    auto next = std::ranges::upper_bound(rows_, y, {}, &Row::y);
    if (next == rows_.begin()) return nullptr;
    const Row& row = *std::prev(next);
    return y < row.y + row.height ? &row : nullptr;
}

const Row* RowList::find(RowKind kind, uint32_t index) const
{
    auto found = std::ranges::find_if(rows_, [&](const Row& r) { return r.kind == kind && r.index == index; });
    return found == rows_.end() ? nullptr : &*found;
}
}

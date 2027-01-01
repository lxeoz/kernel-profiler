#include "graphics/frame_gpu.h"

#include <algorithm>
#include <unordered_map>

namespace kprof
{
namespace
{
void fill(GameFrame& frame, std::vector<const GpuPacket*>& work)
{
    if (work.empty()) return;
    std::ranges::sort(work, {}, &GpuPacket::t0);
    frame.gpuStart = frame.gpuEnd = work.front()->t0;
    for (const GpuPacket* packet : work)
    {
        // Time in which several engines were busy counts once.
        frame.gpuBusy += std::max<int64_t>(packet->t1 - std::max(packet->t0, frame.gpuEnd), 0);
        frame.gpuEnd = std::max(frame.gpuEnd, packet->t1);
        frame.gpuEstimated |= packet->estimated;
    }
}
}

void assignGpuWork(std::span<TrackedFrame> frames, std::span<const GpuPacket> packets)
{
    struct Boundary { int64_t time = 0; TrackedFrame* tracked = nullptr; };
    struct Process
    {
        std::vector<Boundary> frames;
        std::vector<const GpuPacket*> packets;
    };
    std::unordered_map<uint32_t, Process> processes;
    for (TrackedFrame& tracked : frames)
    {
        // A frame that was not seen being queued still takes its place. Otherwise the next one would get the work of both.
        int64_t time = tracked.submitted ? tracked.submitted : tracked.frame.presentStart;
        processes[tracked.frame.process].frames.push_back({ time, &tracked });
    }
    for (const GpuPacket& packet : packets)
        if (auto it = processes.find(packet.process); it != processes.end() && packet.queued) it->second.packets.push_back(&packet);

    std::vector<const GpuPacket*> work;
    for (auto& [pid, process] : processes)
    {
        // With several swap chains, frames may be queued in a different order from their calls to Present.
        std::ranges::stable_sort(process.frames, {}, &Boundary::time);
        std::ranges::sort(process.packets, {}, &GpuPacket::queued);

        auto next = process.packets.begin();
        bool hasStart = false;
        for (const Boundary& boundary : process.frames)
        {
            work.clear();
            for (; next != process.packets.end() && (*next)->queued <= boundary.time; ++next) work.push_back(*next);
            bool hasEnd = boundary.tracked->submitted != 0;
            if (hasStart && hasEnd) fill(boundary.tracked->frame, work);
            hasStart = hasEnd;
        }
    }
}
}

#include "graphics/graphics_collector.h"
#include "base/event_sources.h"
#include "graphics/frame_gpu.h"
#include "graphics/frame_tracker.h"
#include "graphics/game_markers.h"
#include "graphics/gpu_events.h"
#include "graphics/gpu_timeline.h"
#include "graphics/memory_waits.h"

#include <algorithm>

namespace kprof
{
struct GraphicsCollector::State
{
    explicit State(int64_t qpcFrequency) : frames(qpcFrequency), gpu(qpcFrequency), memory(qpcFrequency) {}

    FrameTracker frames;
    GpuTimeline gpu;
    MemoryWaits memory;
    std::vector<GameMarker> markers;
};

namespace
{
uint32_t outputOf(Graphics& graphics, uint64_t adapter, uint32_t source)
{
    constexpr size_t kMost = 64;        // more than any PC has. Keeps the search short with a damaged file
    for (size_t i = 0; i < graphics.outputs.size(); ++i)
        if (graphics.outputs[i].adapter == adapter && graphics.outputs[i].source == source) return (uint32_t)i;
    if (graphics.outputs.size() == kMost) return UINT32_MAX;
    graphics.outputs.push_back({ adapter, source });
    return (uint32_t)graphics.outputs.size() - 1;
}

// Removes the waits that ended before `begin`, and corrects the indices that packets have to the others.
void removeWaitsBefore(Graphics& graphics, int64_t begin)
{
    const auto first = std::ranges::lower_bound(graphics.memoryWaits, begin, {}, &MemoryWait::t1);
    const uint32_t gone = (uint32_t)(first - graphics.memoryWaits.begin());
    if (!gone) return;
    graphics.memoryWaits.erase(graphics.memoryWaits.begin(), first);
    for (GpuPacket& packet : graphics.packets)
        if (packet.memoryWait != MemoryWait::kNone) packet.memoryWait = packet.memoryWait < gone ? MemoryWait::kNone : packet.memoryWait - gone;
}
}

GraphicsCollector::GraphicsCollector(int64_t qpcFrequency) : state_(std::make_unique<State>(qpcFrequency)) {}
GraphicsCollector::~GraphicsCollector() = default;

bool GraphicsCollector::wants(const GUID& provider) { return FrameTracker::wants(provider) || IsEqualGUID(provider, source::GameMarkers); }

void GraphicsCollector::onEvent(EVENT_RECORD& record)
{
    if (auto marker = decodeGameMarker(record)) state_->markers.push_back(*marker);
    decodeGpuEvent(record, state_->gpu, state_->memory);
    state_->frames.onEvent(record);
}

Graphics GraphicsCollector::finish(int64_t begin)
{
    Graphics graphics;
    state_->gpu.build(graphics);
    graphics.memoryWaits = state_->memory.take();
    std::vector<TrackedFrame> frames = state_->frames.finish();
    assignGpuWork(frames, graphics.packets);
    for (const TrackedFrame& tracked : frames)
    {
        if (!tracked.complete || tracked.frame.presentStart < begin) continue;
        for (GeneratedDisplay display : tracked.generated)
        {
            display.frame = (uint32_t)graphics.frames.size();
            graphics.generated.push_back(display);
        }
        graphics.frames.push_back(tracked.frame);
        if (tracked.screenAdapter) graphics.frames.back().output = outputOf(graphics, tracked.screenAdapter, tracked.screenSource);
    }
    std::erase_if(graphics.packets, [&](const GpuPacket& packet) { return packet.t1 && packet.t1 < begin; });
    removeWaitsBefore(graphics, begin);
    graphics.markers = std::move(state_->markers);
    std::erase_if(graphics.markers, [&](const GameMarker& marker) { return marker.time < begin; });
    return graphics;
}
}

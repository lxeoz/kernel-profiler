#pragma once
#include "graphics/frame_tracker.h"
#include <span>

namespace kprof
{
// Gives each frame the GPU work that its process queued since the previous frame. If either frame was not seen being queued,
// it is left without GPU data.
void assignGpuWork(std::span<TrackedFrame> frames, std::span<const GpuPacket> packets);
}

#pragma once
#include "graphics/gpu_timeline.h"
#include "graphics/memory_waits.h"
#include <windows.h>
#include <evntcons.h>

namespace kprof
{
// Decodes the DxgKrnl events about GPU work and waits for video memory. Any other event, or one without the expected data, is
// ignored.
void decodeGpuEvent(const EVENT_RECORD& record, GpuTimeline& timeline, MemoryWaits& memory);
}

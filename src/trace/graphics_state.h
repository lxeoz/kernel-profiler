#pragma once
#include <windows.h>
#include <evntcons.h>
#include <optional>

namespace kprof
{
// A snapshot lists what was already open in the graphics cards with its own events, see capture/graphics_watch.h. Each one wraps
// an event of Windows, which is what this returns; it points to the same data as `record`.
std::optional<EVENT_RECORD> decodeGraphicsState(const EVENT_RECORD& record);
}

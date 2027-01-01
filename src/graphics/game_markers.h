#pragma once
#include "model/graphics.h"
#include <windows.h>
#include <evntcons.h>
#include <optional>

namespace kprof
{
// Decodes the announcement of a step of a frame that games with NVIDIA Reflex make (see GameMarker).
// Empty for any other event, or if its format is not the expected one. process is a PID.
std::optional<GameMarker> decodeGameMarker(const EVENT_RECORD& record);
}

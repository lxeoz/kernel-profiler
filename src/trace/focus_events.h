#pragma once
#include "trace/kernel_events.h"

namespace kprof
{
struct FocusEvent
{
    int64_t time;
    uint32_t before, now;           // identifiers of processes; 0 = none
};
constexpr uint16_t kFocusChangeId = 26;         // of source::Win32k

std::optional<FocusEvent> decodeFocusChange(Payload data, int64_t time);
}

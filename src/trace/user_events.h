#pragma once
#include "trace/kernel_events.h"

#include <evntcons.h>

namespace kprof
{
struct InputBatch
{
    int64_t from = 0, until = 0;
    uint32_t lost = 0;
    std::vector<InputReading> readings;         // `process` holds the PID
};
// What a recording writes about the mouse, see capture/input_meter.h. Readings that make no sense are left out.
std::optional<InputBatch> decodeInputBatch(Payload data);

// Collects what the recording says about the user: when they moved the mouse and which moments they marked.
// Any other event is ignored. Processes are left as PIDs.
class UserEvents
{
public:
    void onEvent(const EVENT_RECORD& record);
    // Both leave out what is before `begin`, where a circular capture is incomplete.
    Input takeInput(int64_t begin);
    std::vector<int64_t> takeMarks(int64_t begin);

private:
    Input input_;
    std::vector<int64_t> marks_;
};
}

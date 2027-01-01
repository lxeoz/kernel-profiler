#pragma once
#include "model/graphics.h"
#include <windows.h>
#include <evntcons.h>
#include <memory>

namespace kprof
{
// Turns the graphics events of a capture into frames and GPU packets. Events must arrive in order, with QPC timestamps.
// In the result, `process` and `thread` hold a PID and a TID, which the caller converts to indices into Trace.
class GraphicsCollector
{
public:
    explicit GraphicsCollector(int64_t qpcFrequency);
    ~GraphicsCollector();
    GraphicsCollector(const GraphicsCollector&) = delete;
    GraphicsCollector& operator=(const GraphicsCollector&) = delete;

    static bool wants(const GUID& provider);
    void onEvent(EVENT_RECORD& record);
    Graphics finish(int64_t begin = 0);     // without what happened before `begin`

private:
    struct State;
    std::unique_ptr<State> state_;
};
}

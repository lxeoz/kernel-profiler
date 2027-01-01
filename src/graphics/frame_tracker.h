#pragma once
#include "model/graphics.h"
#include <windows.h>
#include <evntcons.h>
#include <memory>
#include <vector>

namespace kprof
{
struct TrackedFrame
{
    GameFrame frame;                    // without the GPU data
    int64_t submitted = 0;              // when it was queued to the GPU, after the work of the frame; 0 = not seen
    std::vector<GeneratedDisplay> generated;    // shown along with it by the driver; without the index of the frame
    uint64_t screenAdapter = 0;         // graphics card and video output that showed the frame; 0 = not seen
    uint32_t screenSource = 0;
    bool complete = false;              // tracked to the end and Present did not fail
};

// Follows each Present from the call to the screen. The work is done by PresentData, the library of PresentMon.
class FrameTracker
{
public:
    explicit FrameTracker(int64_t qpcFrequency);
    ~FrameTracker();

    static bool wants(const GUID& provider);
    void onEvent(EVENT_RECORD& record);
    std::vector<TrackedFrame> finish(); // by presentStart

private:
    struct State;
    std::unique_ptr<State> state_;
};
}

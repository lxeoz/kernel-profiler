#pragma once
#include "model/trace.h"

// Input latency: from when Windows reads a movement of the mouse until the first frame that the game made knowing it is
// on the screen. The delays of the mouse and of the screen itself are not included: the PC cannot measure them.
namespace kprof
{
class InputLatency
{
public:
    InputLatency(const Trace& trace, uint32_t process);
    bool known() const { return !readings_.empty(); }
    // Counts from the last movement that the game received before presenting the frame. -1 if it received none since
    // `since`, the start of the frame, or if the frame was never shown.
    int64_t of(const GameFrame& frame, int64_t since) const;

private:
    std::vector<InputReading> readings_;        // of that program, sorted by `seen`
};
}

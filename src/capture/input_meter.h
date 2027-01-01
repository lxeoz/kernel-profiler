#pragma once
#include "capture/private_listener.h"

#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace kprof
{
// The only input events that are ever listened to: Windows read a device, a program moved the mouse (as game streaming programs
// do), and a program picked up a message.
const EventProvider& inputProvider();

// What is recorded: a program found out at `seen` about a movement of the mouse that Windows had read at `read`.
struct InputSlice
{
    int64_t read = 0, seen = 0;     // QPC
    uint32_t pid = 0, zero = 0;
};
static_assert(sizeof(InputSlice) == 24);        // as it is written in the capture
struct InputBatchHeader
{
    int64_t from = 0, until = 0;    // everything in between was heard: without slices, the mouse did not move
    uint32_t lost = 0, count = 0;
};
static_assert(sizeof(InputBatchHeader) == 24);
constexpr size_t kInputsPerBatch = 2000;        // an event cannot be longer than 64 KB

// Joins each reading of the mouse with the moment when a program noticed it. Nothing about the keyboard is kept, not even when a
// key was pressed, because the rhythm of typing already says something about what was typed. The mouse is enough to measure the delay.
class InputPairs
{
public:
    explicit InputPairs(int64_t frequency) : millisecond_(frequency / 1000) {}
    void onRead(int64_t time, uint32_t device);
    void onSeen(int64_t time, uint32_t pid);
    std::vector<InputSlice> take();

private:
    int64_t millisecond_;
    std::optional<int64_t> lastMouse_;                      // empty if the last device read was not a mouse
    std::unordered_map<uint32_t, int64_t> reported_;        // by PID: the last movement that the program already knew about
    std::vector<InputSlice> slices_;
};

// Writes into a recording how long programs took to notice the mouse. The events of Windows also say which key was pressed, so they
// never go to the recording: only this program receives them, and it only looks at when they happened.
class InputMeter final : public PrivateListener
{
public:
    static Result<std::unique_ptr<InputMeter>> start(TRACEHANDLE recording);
    ~InputMeter() { close(); }                  // writes what was left

private:
    InputMeter();
    void hear(const EVENT_RECORD& record) override;
    void write(int64_t until) override;

    InputPairs pairs_;
};
}

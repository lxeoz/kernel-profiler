#pragma once
#include "base/error.h"
#include "base/unique_handle.h"
#include "capture/live_frames.h"

#include <windows.h>
#include <evntcons.h>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace kprof
{
// Receives every frame presented on the PC, in batches about once per second. It has its own session: that
// of the recording has thousands of times more events, and following it live would disturb the game.
class PresentListener
{
public:
    // Only while this process holds the capture lock, that is, while it records.
    static Result<std::unique_ptr<PresentListener>> start();
    ~PresentListener();
    PresentListener(const PresentListener&) = delete;
    PresentListener& operator=(const PresentListener&) = delete;

    bool flush();                               // makes Windows deliver what it is still holding. False if the session no longer exists
    HANDLE arrived() const { return arrived_.get(); }       // signaled when there is something to take; resets itself
    std::vector<LivePresent> take();
    bool missedAny();                           // some frames were lost, in Windows or in this queue

private:
    PresentListener() = default;
    static void WINAPI onEvent(EVENT_RECORD* record);
    static ULONG WINAPI onBuffer(EVENT_TRACE_LOGFILEW* log);

    UniqueHandle arrived_;
    TRACEHANDLE session_ = 0;
    TRACEHANDLE reader_ = INVALID_PROCESSTRACE_HANDLE;
    std::vector<LivePresent> batch_;                        // only used by the reading thread
    std::mutex mutex_;
    std::vector<LivePresent> ready_;
    bool dropped_ = false;
    std::jthread thread_;
};

// Empty if it is not a frame, or if it is damaged.
std::optional<LivePresent> decodePresent(const EVENT_RECORD& record);
}

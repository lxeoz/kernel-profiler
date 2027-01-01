#pragma once
#include <chrono>
#include <optional>

namespace kprof::cli
{
// While it exists, Ctrl+C (or closing the console) wakes wait() instead of killing the
// process, so that the ETW session stops cleanly. Only one instance at a time.
class StopSignal
{
public:
    StopSignal();
    ~StopSignal();
    StopSignal(const StopSignal&) = delete;
    StopSignal& operator=(const StopSignal&) = delete;

    void wait(std::optional<std::chrono::milliseconds> limit);  // no limit = until Ctrl+C
    bool consoleClosed() const;     // very little time left: exit now
};
}

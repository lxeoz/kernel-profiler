#pragma once
#include "base/error.h"
#include "capture/capture_profile.h"
#include "capture/counter_plan.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace kprof
{
struct RecorderOptions
{
    CaptureProfile profile = CaptureProfile::Diagnose;
    uint32_t sampleHz = 1000;
    uint32_t megabytes = 256;       // of kernel memory, which cannot be paged out
    CounterRequest counters;
    CaptureExtras extras;                   // only with Diagnose
};

struct SnapshotSummary
{
    uint32_t eventsLost = 0;                // since the session started
    double seconds = 0;                     // how much time it covers; 0 if unknown
    std::vector<std::string> warnings;      // the file is usable but something is missing
};

// Records continuously in memory, overwriting the oldest data, and saves what it holds to a file on
// request, without stopping. The caller decides when. Not thread-safe.
class FlightRecorder
{
public:
    static Result<FlightRecorder> start(const RecorderOptions& options);
    FlightRecorder(FlightRecorder&&) noexcept;
    FlightRecorder& operator=(FlightRecorder&&) noexcept;
    ~FlightRecorder();                      // stops the session

    Result<SnapshotSummary> snapshot(const std::filesystem::path& output);
    Result<void> stop();
    uint32_t eventsLost();                  // so far
    const std::vector<std::string>& warnings() const;
    bool mark();                            // records that the user noticed something just now; false if it could not be written

private:
    struct State;
    explicit FlightRecorder(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}

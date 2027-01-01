#pragma once
#include "base/error.h"
#include "capture/capture_profile.h"
#include "capture/counter_plan.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kprof
{
struct CaptureOptions
{
    std::filesystem::path output;
    uint32_t sampleHz = 1000;
    CaptureProfile profile = CaptureProfile::Diagnose;
    // The caller stops the recording; this only limits how much disk an abandoned one can take up.
    std::optional<std::chrono::milliseconds> duration;
    CounterRequest counters;
    std::optional<uint64_t> maxBytes;       // stricter than the usual limits
    CaptureExtras extras;                   // only with Diagnose
};

struct CaptureSummary
{
    uint32_t buffersWritten = 0;
    uint32_t eventsLost = 0;
    uint32_t buffersLost = 0;
    bool cut = false;       // it reached its size limit: the end is missing, and the counts are 0 if Windows stopped it
    std::vector<std::string> warnings;      // the file is good but something is missing
};

struct CaptureProgress
{
    uint64_t bytes = 0;         // on disk
    uint32_t eventsLost = 0;
    bool full = false;          // it has to be stopped now: it reached its size limit or the disk is filling up
};

// ETW session that records to a file from start() to stop(). If it is destroyed without being
// stopped, it still stops and restores the system sampling interval.
class CaptureSession
{
public:
    static Result<CaptureSession> start(const CaptureOptions& options);
    CaptureSession(CaptureSession&&) noexcept;
    CaptureSession& operator=(CaptureSession&&) noexcept;
    ~CaptureSession();

    // Call it every so often and stop when it says `full`: nothing else enforces the limits.
    CaptureProgress progress();
    bool full() { return progress().full; }
    Result<CaptureSummary> stop();
    // Problems that do not prevent recording (e.g. no call stacks).
    const std::vector<std::string>& warnings() const;
    bool mark();                            // records that the user noticed something just now; false if it could not be written

private:
    struct State;
    explicit CaptureSession(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}

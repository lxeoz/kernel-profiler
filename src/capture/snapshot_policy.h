#pragma once
#include "capture/live_frames.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace kprof
{
// Decides when a stutter is worth a file: not one per stutter, and not before it is over.
class SnapshotPolicy
{
public:
    using Clock = std::chrono::steady_clock;
    // Time to wait after the stutter, so that the file shows it whole.
    static constexpr std::chrono::milliseconds kAfter{ 1000 };
    // Time without saving after each file. Saving uses the disk and can cause a stutter of its own, and
    // until the memory fills with new data another file would repeat the last one.
    static constexpr std::chrono::seconds kRest{ 15 };
    // The first few files, enough for a short session, can be close together. Later ones are further apart: otherwise a game that
    // stutters all the time would use up the limit in its first minutes.
    static constexpr std::chrono::seconds restAfter(uint32_t files)
    {
        return files < 5 ? kRest : files < 10 ? std::chrono::minutes(1) : std::chrono::minutes(5);
    }
    // A stutter this many times longer than any saved before does not wait for restAfter().
    static constexpr double kMuchWorse = 2;

    explicit SnapshotPolicy(uint32_t limit) : limit_(limit) {}

    void slowFrame(const LiveSlowFrame& frame, Clock::time_point now)
    {
        if (tried_ >= limit_ || (restUntil_ && now < *restUntil_) || (spacedUntil_ && now < *spacedUntil_ && frame.ms < kMuchWorse * worst_)) return;
        if (!waiting_) due_ = now + kAfter;
        if (!waiting_ || frame.ms > waiting_->ms) waiting_ = frame;     // the file is named after the worst one
    }
    // When to ask take() again; empty if nothing is waiting.
    std::optional<Clock::time_point> due() const { return waiting_ ? std::optional(due_) : std::nullopt; }
    // The stutter to save now, if any.
    std::optional<LiveSlowFrame> take(Clock::time_point now)
    {
        if (!waiting_ || now < due_) return std::nullopt;
        ++tried_;
        worst_ = std::max(worst_, waiting_->ms);
        spacedUntil_ = now + restAfter(tried_);
        return std::exchange(waiting_, std::nullopt);
    }
    // Call it after any snapshot, also those asked for by hand.
    void rest(Clock::time_point now)
    {
        waiting_.reset();
        restUntil_ = now + kRest;
    }

    // Call it when the stutter given by take() has been saved. One that could not be saved still counts towards the
    // limit: on a full disk it would be tried again and again.
    void kept() { ++saved_; }

    uint32_t saved() const { return saved_; }
    bool exhausted() const { return tried_ >= limit_; }

private:
    uint32_t limit_;
    uint32_t tried_ = 0, saved_ = 0;
    std::optional<LiveSlowFrame> waiting_;
    Clock::time_point due_;
    std::optional<Clock::time_point> restUntil_, spacedUntil_;
    double worst_ = 0;              // longest one given by take(), in ms
};
}

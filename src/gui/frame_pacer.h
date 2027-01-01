#pragma once
#include <algorithm>
#include <chrono>
#include <optional>

namespace kprof::gui
{
// Decides when to draw: only when asked, and never more often than the interval. VSync is not enough
// for that: a driver setting can turn it off for every program, and then a mouse that reports 1000
// times per second makes the window draw 2000 times.
class FramePacer
{
public:
    using Clock = std::chrono::steady_clock;

    void request(int frames) { pending_ = std::max(pending_, frames); }
    void setInterval(Clock::duration interval) { interval_ = interval; }

    void cancel() { pending_ = 0; }

    bool pending() const { return pending_ > 0; }
    // Time until the next frame, zero if it is due; empty if none was asked for.
    std::optional<Clock::duration> remaining(Clock::time_point now) const
    {
        if (!pending_) return std::nullopt;
        if (!last_) return Clock::duration::zero();
        return std::clamp(*last_ + interval_ - now, Clock::duration::zero(), interval_);
    }
    // Called before drawing, so that a request made while drawing leads to another frame.
    void begin(Clock::time_point now)
    {
        last_ = now;
        pending_ = std::max(pending_ - 1, 0);
    }

private:
    Clock::duration interval_ = std::chrono::milliseconds(16);
    std::optional<Clock::time_point> last_;
    int pending_ = 0;
};
}

#pragma once
#include "gui/recorder.h"
#include "session/play_session.h"

#include <chrono>
#include <optional>

namespace kprof::gui
{
// Builds a PlaySession out of the events of the recorder while it watches.
class SessionTracker
{
public:
    // slowMs, slowRatio: the rule for a slow frame that the recorder was given.
    void handle(const RecorderEvent& event, double slowMs, double slowRatio);

    const PlaySession* current() const { return session_ ? &*session_ : nullptr; }       // null while nothing is watched
    // The session, when it is time to save it: after each capture and every so often, so that little is lost if the PC crashes.
    std::optional<PlaySession> toSave(std::chrono::steady_clock::time_point now);
    const PlaySession* ended() const { return ended_ ? &*ended_ : nullptr; }
    std::optional<PlaySession> takeEnded();                 // the one that has ended, only once
    void end(int64_t at = 0);                               // the window is closing; 0 = now

private:
    static constexpr std::chrono::minutes kEvery{ 1 };

    std::optional<PlaySession> session_, ended_;
    bool changed_ = false, urgent_ = false;
    std::chrono::steady_clock::time_point saved_{};
};
}

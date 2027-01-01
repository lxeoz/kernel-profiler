#include "gui/session_tracker.h"
#include "session/session_files.h"

#include <utility>

namespace kprof::gui
{
void SessionTracker::handle(const RecorderEvent& event, double slowMs, double slowRatio)
{
    using enum RecorderEvent::Kind;
    if (event.kind == Started)
    {
        end(event.at);
        if (event.memory) session_ = beginSession(slowMs, slowRatio, event.at);
        changed_ = urgent_ = false;
        saved_ = std::chrono::steady_clock::now();
        return;
    }
    if (!session_) return;
    switch (event.kind)
    {
    case Played:
        session_->played(event.played.process, event.game, event.played.seconds, event.played.frames);
        break;
    case Slow:
        for (const remote::SlowFrames::Frame& frame : event.slow.frames) session_->addSlow(event.slow.process, event.slow.game, frame.end, frame.ms, frame.usualMs);
        changed_ = true;
        break;
    case Saved:
        // A capture that cannot be read counts as not saved.
        if (auto capture = describeCapture(event.file, event.saved.process, event.saved.until, event.saved.seconds))
        {
            session_->addCapture(std::move(*capture));
            changed_ = urgent_ = true;
        }
        break;
    case Watched:
        session_->slowMs = event.watched.slowMs;
        session_->slowRatio = event.watched.slowRatio;
        session_->missed |= event.watched.missed;
        break;
    case Stopped:
        end(event.at);
        break;
    default:
        break;
    }
}

void SessionTracker::end(int64_t at)
{
    if (!session_) return;
    endSession(*session_, at);
    if (!session_->empty()) ended_ = std::move(session_);
    session_.reset();
}

std::optional<PlaySession> SessionTracker::toSave(std::chrono::steady_clock::time_point now)
{
    if (!session_ || !changed_ || (!urgent_ && now - saved_ < kEvery)) return std::nullopt;
    changed_ = urgent_ = false;
    saved_ = now;
    return session_;
}

std::optional<PlaySession> SessionTracker::takeEnded() { return std::exchange(ended_, std::nullopt); }
}

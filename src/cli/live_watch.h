#pragma once
#include "capture/live_frames.h"
#include "capture/present_listener.h"

#include <map>
#include <memory>
#include <string>

namespace kprof::cli
{
// The game being recorded and its pace, while it is recorded.
class LiveWatch
{
public:
    static Result<std::unique_ptr<LiveWatch>> start(const SlowFrameRule& rule, uint32_t window);

    HANDLE arrived() const { return listener_->arrived(); }
    std::vector<LiveSlowFrame> collect();       // call it when arrived() is set; returns the late frames of the game
    void update();                              // once per second: works out which program is the game
    uint32_t game() const { return frames_.game(); }
    std::string gameName() const;               // empty if there is none
    LiveSecond lastSecond(size_t slices) const;
    uint64_t takeFrames() { return frames_.takeFrames(); }      // of the game, since the last call
    bool alive() const { return alive_; }       // false once something else has ended the session: nothing more will come
    bool missedAny() { return listener_->missedAny(); }     // some frames were not delivered

private:
    LiveWatch(const SlowFrameRule& rule, uint32_t window);
    int64_t settled() const;

    uint32_t window_;                           // the PID of this program's window, or 0
    LiveFrames frames_;
    std::unique_ptr<PresentListener> listener_;
    std::map<uint32_t, std::string> names_;     // without those that are ignored
    bool alive_ = true;
};

std::string programName(uint32_t process);
}

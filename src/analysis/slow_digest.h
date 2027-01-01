#pragma once
#include "analysis/cause_group.h"
#include "analysis/game_study.h"

#include <functional>
#include <string>
#include <vector>

// The slow frames of a capture, independent of its trace, to combine them with those of other captures. The same cause
// has the same key in all of them.
namespace kprof
{
struct SlowDigest
{
    uint32_t pid = 0;
    int64_t t0 = 0, t1 = 0;             // QPC, which is the same clock for all the captures of a session
    double ms = 0, usualMs = 0;
    // Its main cause is certain. As in the findings, nothing is certain in a capture with lost events or where the
    // screen contradicts the frames.
    bool conclusive = false;
    CauseGroup group = CauseGroup::Unknown;
    std::string key;                    // of its main cause: "disk", "background_cpu:chrome.exe"; empty if it is not known
    std::string title;                  // of that cause: "Waiting for the disk"
    std::string detail;                 // about this frame: "Waiting for the disk: pakchunk12.pak"
};
// Of the main window of the game, by time. wanted: a filter; empty = all of them.
std::vector<SlowDigest> digestSlowFrames(const Trace& trace, const GameStudy& study, FrameNamer& namer, const std::function<bool(const SlowFrame&)>& wanted = {});
}

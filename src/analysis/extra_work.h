#pragma once
#include "analysis/frame_blame.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Which part of the work of a thread grew in the slow frames. Knowing that a thread worked for longer does not say what it did:
// here the code that it ran is compared with what it ran in the normal frames around them.
namespace kprof
{
// A kind of work in the path of a frame: that of the thread that presents, or that of others that it waited for.
struct WorkOwner
{
    CauseCategory category = CauseCategory::Unknown;        // OwnCpu or OtherThread
    uint32_t process = kNoIndex;
    auto operator<=>(const WorkOwner&) const = default;
};

struct GrownWork
{
    std::string name;                   // as FrameNamer gives it, or the file name of a module
    bool module = false;
    double usualMs = 0, nowMs = 0;      // per frame, on average, counting what it calls
    // Its threads also ran it for longer, whether the frame was waiting for it or not. If not, all that is known is that the frame
    // had to wait for it for longer.
    bool longer = false;
    std::string inside;                 // the function of the system where most of the extra time was; empty if it was in its own code

    double grewMs() const { return nowMs - usualMs; }
    bool isNew() const;                 // the normal frames hardly run it
};

struct ExtraWork
{
    size_t frames = 0;                  // slow frames that were put together
    std::vector<GrownWork> grown;       // only what chance does not explain, largest first. None of them is part of another
    bool fewSamples = false;            // nothing could be told because there are hardly any CPU samples
};
// slow: frames of blame. The more there are, the smaller the changes that can be told from chance.
ExtraWork findExtraWork(const Trace& trace, const SequenceBlame& blame, std::span<const SlowFrame* const> slow, std::span<const WorkOwner> owners, FrameNamer& namer);
// "In these frames, UpdateAnimation took 3.1 ms more than usual (5.2 ms instead of 2.1 ms)." Empty if nothing is known to have
// grown. frames: what to call them: "In these frames".
std::string extraWorkText(const ExtraWork& work, std::string_view frames);

// "Around these frames the processor was at 3.10 GHz, and around the normal ones at 4.20 GHz." Empty if it was not clearly slower,
// or if its speed was not recorded often enough to tell.
std::string slowerProcessorText(const Trace& trace, const SequenceBlame& blame, std::span<const SlowFrame* const> slow, uint32_t thread);
}

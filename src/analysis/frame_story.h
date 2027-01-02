#pragma once
#include "analysis/frame_blame.h"

#include <string>
#include <vector>

// Why one frame was slow, told step by step with the evidence behind each step.
namespace kprof
{
struct StoryFile
{
    std::string name;
    std::string path;                       // the whole path, which can contain the name of the Windows user
    uint32_t operations = 0;
    int64_t ticks = 0;
};

// One step of the chain of causes, with the evidence behind it.
struct StoryStep
{
    std::string text;                       // "render waited 38.8 ms for lock-holder."
    std::string detail;                     // less important data; may be empty
    SegmentKind kind = SegmentKind::Unknown;
    int64_t t0 = 0, t1 = 0;
    uint32_t thread = kNoIndex;             // whose activity proves it
    uint32_t cpu = kNoIndex;                // only if everything happened on one
    uint32_t interrupt = kNoIndex, io = kNoIndex;
    std::vector<StoryFile> files;           // what the disk was busy with, most time first; empty if unknown
    std::vector<std::string> waitedIn;      // the stack of the thread while it waited, leaf to root
};

struct HotFunction
{
    std::string name;
    uint32_t samples = 0;
};

struct CauseStory
{
    uint32_t cause = kNoIndex;              // in SlowFrame::causes; kNoIndex = the unexplained part
    std::string title;
    std::string meaning;                    // what such a cause is, for who has never heard of it
    std::string summary;                    // how much more than in a normal frame
    std::string split;                      // "By thread: GameThread 62%, RHIThread 25%, others 13%."; empty if one thread stands for all
    std::string recognized;                 // what kind of work it was and how that is known; empty if it is not known
    std::string work;                       // whether it did more work or did it more slowly; empty if not known
    std::vector<StoryStep> steps;           // from the frame to the culprit
    std::vector<HotFunction> functions;     // most samples first; empty for waits
    uint32_t samples = 0;                   // taken during the cause, in any function
};

struct FrameStory
{
    std::string headline;                   // "53.5 ms instead of 10.5 ms"
    std::string summary;
    std::vector<std::string> doubts;        // why it is not conclusive, in full sentences
    std::vector<std::string> notes;         // what was wrong with the PC meanwhile, which may be unrelated, and what the game itself reported
    std::vector<CauseStory> causes;         // the ones worth telling, main one first
};
FrameStory frameStory(const Trace& trace, const SlowFrame& slow, FrameNamer& namer);
}

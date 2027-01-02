#pragma once
#include "analysis/findings.h"
#include "analysis/formatters.h"
#include "analysis/frame_blame.h"
#include "analysis/frame_story.h"

// The wording of causes and verdicts, shared by the console, the reports and the window so that they all say the same.
namespace kprof
{
// Stable key for CSV: cpu, preempted, scheduler, interrupt, lock, disk, fault, gpu, wait, unknown.
std::string_view causeKey(CauseCategory category);
std::string_view causeTitle(CauseCategory category, SegmentKind what = SegmentKind::Unknown);        // "Its own CPU work"

// The culprit in one line: process (PID) and thread (TID), or the routine of a driver.
std::string culpritText(const Trace& trace, uint32_t process, uint32_t thread, Frame routine, CauseCategory category, FrameNamer& namer);
// What it was doing meanwhile, if that adds to the category: "which was still working". Otherwise empty.
std::string_view activityText(CauseCategory category, SegmentKind what);
// The function with the most samples during the cause. Empty without samples, as in a wait.
std::string hottestFunction(const Trace& trace, const SlowFrame& slow, const FrameCause& cause, FrameNamer& namer);
std::string doubtsText(uint8_t doubts);                     // empty if the diagnosis is conclusive
std::string_view causeShortTitle(CauseCategory category, SegmentKind what);     // a few words, for narrow columns
// What the capture lacks, in full sentences; empty if it is complete.
std::string missingDataText(const Trace& trace);

// The thread that presents the frames. The wording of a cause depends on whether it is about that thread or another one.
struct Presenter
{
    uint32_t process = kNoIndex, thread = kNoIndex;
};
Presenter presenterOf(const Trace& trace, const SlowFrame& slow);
// causeTitle with what is known besides the category: "Sleeping on a timer".
std::string_view causeTitle(const FrameCause& cause, Presenter presenter);
// What that means for the game, in one or two sentences for who has never heard of threads.
// several: whether it comes from several threads.
std::string_view causeMeaning(const FrameCause& cause, Presenter presenter, bool several = false);
// The cause and who or what was behind it, in one line that cannot be read backwards: "Waited for GameThread", "Lost the CPU to
// chrome.exe", "Disk: level.pak". title: what to say if who is empty, and before it in the causes without a verb of their own.
std::string causeLabel(CauseCategory category, std::string_view title, std::string_view who);
// What to say instead of a cause for a frame without a main one: "Unexplained" or "Several causes".
std::string_view noCauseTitle(const SlowFrame& slow);

// How a cause is divided among threads. A single one that took nearly everything stands for all of it.
struct ThreadSplit
{
    bool several = false;
    bool mostly = false;                    // top took more than half
    std::string top;                        // the name of the largest; several threads with the same name count as one
    std::string text;                       // "GameThread 62%, RHIThread 25%, others 13%"; empty if it is only one or all have the same name
};
ThreadSplit splitByThread(const Trace& trace, std::span<const ThreadShare> threads);
// That text for a cause, only if it is about what those threads were doing. In the others, the threads are the ones that waited.
std::string threadSplitText(const Trace& trace, const FrameCause& cause);

// Why a stretch of a frame is not explained, to go after "it was stopped:". Empty if it is explained.
std::string unknownReasonText(const Trace& trace, const ChainSegment& segment);
// What was missing to explain the unexplained part of those frames, in a sentence that names the main reason, even if it is spread
// over many small pieces. Empty if there is no such part.
std::string unexplainedReason(const Trace& trace, std::span<const SlowFrame> frames);

// To go after "went to": "waiting for its thread lock-holder, which was still working". files: what the disk was busy with, if known.
std::string causePhrase(const Trace& trace, Presenter presenter, const FrameCause& cause, FrameNamer& namer, std::string_view files = {});
// "other threads of its own, mostly RHIThread (62%)". Only for several threads.
std::string threadsText(const Trace& trace, uint32_t home, uint32_t process, const ThreadSplit& split);
// The culprit in a few words. Empty if it is the presenting thread itself.
std::string culpritShortText(const Trace& trace, Presenter presenter, const FrameCause& cause, FrameNamer& namer);
// The cause without its figures, to describe a total with the functions above.
FrameCause asCause(const CauseTotal& total);
std::string rhythmText(const Trace& trace, const Periodicity& period);          // "every 500 ms"; empty without a rhythm

// What the hardware counters say about the frames that have it as their main cause: " In 5 of the 6 frames it leads, ...",
// with the space before it. Empty if they do not say the same about most of them.
std::string workSummary(const SequenceBlame& blame, const CauseTotal& total);

struct StutterVerdict
{
    std::string title;                      // "146 slow frames cost 3.25 s"
    std::string summary;                    // what caused most of it
    std::string confidence;                 // how many diagnoses are conclusive; empty without slow frames
    std::vector<std::string> notes;         // what limits these conclusions
};
// What makes a frame slow, to go after "it took": "more than 40% and 4 ms longer than the frames around it".
std::string slowRuleText(const FrameBlameOptions& options = {});
// To show wherever there are no slow frames, because that does not mean that the game runs well.
std::string noSlowFramesText(const FrameBlameOptions& options = {});
// costs: what whatCostTime found in those frames, so that it gives the same main cause and share as the findings.
StutterVerdict stutterVerdict(const Trace& trace, const SequenceBlame& blame, FrameNamer& namer, const SeenCheck& seen = {}, std::span<const Finding> costs = {},
    const FrameBlameOptions& options = {});

// The name to show for an entry of Trace::environment. An unknown one stays as it is.
std::string settingTitle(const std::string& key);
}

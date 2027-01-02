#pragma once
#include "analysis/rhythm.h"
#include "analysis/wake_chain.h"
#include "analysis/work_change.h"

// Which frames took too long and why. What gets explained is the extra time over the normal frames
// around each one, not the total.
namespace kprof
{
struct ProgramChoice;

struct FrameBlameOptions
{
    uint32_t process = kNoIndex;        // only this one; kNoIndex = all
    // A frame is slow if it exceeds both ratio * median and median + extraMs. The ratio is below 1.5, which
    // is what a missed refresh takes at 30 fps on 60 Hz or at 60 fps on 120 Hz: with exactly 1.5, chance
    // would decide which ones count.
    double ratio = 1.4;
    double extraMs = 4;
    uint32_t medianFrames = 31;
    uint32_t minNeighbours = 8;         // with fewer frames around it, a frame is not judged
    double pauseMs = 2000;              // a frame this long is not a stutter but a loading screen, a menu or a hidden window
    double mostAway = 0.5;              // share of its time that the game was not in front; above it, those frames are judged like the others
    uint32_t referenceFrames = 16;      // normal frames to compare with
    double maxUnexplained = 0.25;       // share of the excess; above it, the result is not conclusive
    WakeChainOptions chain;
    const ProgramChoice* programs = nullptr;    // the result of choosePrograms, if the caller already has it
};

// Idle: a program that only draws when something changes had nothing to draw.
// Away: another program was in front of the game, which many games take as a reason to slow down.
enum class FrameVerdict : uint8_t { Normal, Slow, Pause, Idle, Away, NotJudged };
constexpr bool isGap(FrameVerdict verdict) { return verdict == FrameVerdict::Pause || verdict == FrameVerdict::Idle; }
// Whether the figures leave it out.
constexpr bool isLeftOut(FrameVerdict verdict) { return isGap(verdict) || verdict == FrameVerdict::Away; }

// A frame as it is judged: from the end of the previous Present of the swap chain to the end of its own.
struct FrameWindow
{
    uint32_t frame = 0;                 // index in Graphics::frames
    int64_t t0 = 0, t1 = 0;             // both 0 if the window is not fully inside the capture
    int64_t median = 0;                 // duration it was compared with; 0 if not judged
    FrameVerdict verdict = FrameVerdict::NotJudged;
};

struct FrameSequence
{
    uint32_t process = 0;
    uint64_t swapChain = 0;
    std::vector<FrameWindow> frames;    // by time; without those made by a frame generator
    bool onDemand = false;              // see ProgramFrames
};

std::vector<FrameSequence> judgeFrames(const Trace& trace, const FrameBlameOptions& options = {});

enum class CauseCategory : uint8_t
{
    OwnCpu,             // the presenting thread worked more
    Preempted,          // ready to run, but FrameCause::thread had the CPU
    SchedulerDelay,     // ready to run and its CPU idle: Windows took this long to start it
    Interrupt,          // DPC or ISR of a driver
    OtherThread,        // waiting for FrameCause::thread, which was running or, by `what`, asleep (Timer) or yielding (Ready)
    Disk,               // or, if what is FileCall, a file operation that was slow without using the disk
    HardFault,
    Gpu,                // or, if what is VideoMemory, memory that was not ready on the graphics card
    DeliberateWait,     // the thread itself slept (Timer), yielded its CPU (Ready) or waited for the display (Vsync)
    Unknown
};

// How much of a cause is due to each thread.
struct ThreadShare
{
    uint32_t thread = kNoIndex;
    int64_t ticks = 0;
};

// Something spread over several threads of a process, or several routines of a driver, is a single
// cause. Otherwise, work that moves between threads would look new in every frame. thread and
// routine are the ones that contribute most.
struct FrameCause
{
    CauseCategory category = CauseCategory::Unknown;
    SegmentKind what = SegmentKind::Unknown;    // what was happening meanwhile
    uint32_t process = kNoIndex;        // the one responsible: the one on the CPU, or the owner of the lock or of the packet
    uint32_t thread = kNoIndex;
    Frame routine = 0;                  // only for Interrupt
    std::vector<ThreadShare> threads;   // the ones that took longer than usual and by how much, largest first; empty for Interrupt
    int64_t excess = 0;                 // total - typical
    int64_t total = 0, typical = 0;     // in this frame, and on average in the normal ones
    bool induced = false;               // a wait for the next refresh that is a consequence of the other causes
    std::vector<uint32_t> segments;     // in SlowFrame::chain, longest first
    WorkChange work;                    // only for Running: whether it was more work or the same work slower
    // How much of excess passed inside calls that create pipelines of Direct3D 12. Always 0 for what can stop a
    // thread whatever it is doing, such as an interrupt or another program.
    int64_t extraInPipelines = 0;
    bool creatingPipelines = false;     // extraInPipelines is at least half of excess
    std::vector<uint32_t> pipelines;    // created in this frame; indices in Trace::pipelines
};

enum Doubt : uint8_t
{
    kLostEvents = 1,
    kUnexplained = 2,
    kFewReferences = 4,                 // hardly any normal frames to compare with
    kNotSeen = 8,                       // the screen kept its pace, in a sequence with DisplayCheck::rhythmDiffers
    kFewSamples = 16,                   // running but hardly sampled: something that Windows cannot see may have stopped the CPU
};

// excess = sum of causes[].excess + unexplained.excess - saved
struct SlowFrame
{
    FrameWindow window;
    int64_t typical = 0;                // mean duration of the normal frames it is compared with
    int64_t excess = 0;
    int64_t saved = 0;                  // how much shorter than usual other parts of the frame were
    CauseCategory category = CauseCategory::Unknown;    // that of causes[0], or Unknown
    std::vector<FrameCause> causes;     // with excess, largest first; the induced ones at the end
    FrameCause unexplained;
    uint32_t references = 0;
    uint8_t doubts = 0;                 // combination of Doubt
    bool undecided = false;             // its causes could be different if the kernel functions had names
    WakeChain chain;
    std::vector<uint32_t> comparedWith; // the normal frames, in Graphics::frames. See SequenceBlame::normal

    bool conclusive() const { return doubts == 0; }
};

// A stretch of the path of a frame in which a thread was working: the one that presents (OwnCpu) or one that it waited for.
struct WorkSpan
{
    int64_t t0 = 0, t1 = 0;
    uint32_t thread = kNoIndex;
    CauseCategory category = CauseCategory::OwnCpu;
};
std::vector<WorkSpan> workIn(const WakeChain& chain);       // by time

// A frame that slow ones were compared with.
struct NormalFrame
{
    uint32_t frame = kNoIndex;          // in Graphics::frames
    int64_t t0 = 0, t1 = 0;
    std::vector<WorkSpan> work;
};

// How much of what the frame lost is due to one of its causes, or to its unexplained part. The parts of a frame can add up to
// more than it lost, because others were shorter than usual, and each one is lowered in the same proportion. A wait that is
// only a consequence counts as part of what led to it. This way they always add up to SlowFrame::excess, and every share of
// the time lost has to come from here.
int64_t lostTo(const SlowFrame& slow, const FrameCause& part);
// For a frame without a main cause: whether that is because most of its delay is not explained. If not, it has several causes.
bool isMostlyUnexplained(const SlowFrame& slow);

// The same cause in all the slow frames.
struct CauseTotal
{
    CauseCategory category = CauseCategory::Unknown;
    SegmentKind what = SegmentKind::Unknown;
    uint32_t process = kNoIndex, thread = kNoIndex;
    Frame routine = 0;
    std::vector<ThreadShare> threads;   // as in FrameCause, of all the frames
    bool creatingPipelines = false;
    int64_t excess = 0;                 // sum of lostTo over all slow frames
    int64_t worst = 0;
    uint32_t worstFrame = kNoIndex;     // in Graphics::frames
    uint32_t frames = 0;                // in how many it appears
    uint32_t leading = 0;               // of how many it is the main cause
    Periodicity period;                 // of the frames it is the main cause of
};

// Identifies a cause: it is equal for the same cause in any frame and in the totals.
struct CauseId
{
    CauseCategory category = CauseCategory::Unknown;
    SegmentKind what = SegmentKind::Unknown;
    uint32_t process = kNoIndex;
    uint32_t module = 0;                // only for Interrupt: the driver
    bool creatingPipelines = false;
    auto operator<=>(const CauseId&) const = default;
};
CauseId idOf(const FrameCause& cause);
CauseId idOf(const CauseTotal& total);

// What the screen showed of the frames of a swap chain. Anything that adds, paces or discards frames after
// Present makes the times of Present differ from what is seen. Which of those it was is not known.
struct DisplayCheck
{
    uint32_t frames = 0, known = 0;     // judged, and how many of them are known to have been shown or not
    uint32_t neverShown = 0;            // SeenCheck tells whether that is a problem
    uint32_t notSeen = 0;               // slow frames during which the screen kept its usual pace
    // The screen kept its pace in so many of the slow frames that it is doubtful that they were slow.
    bool rhythmDiffers = false;
};

struct SequenceBlame
{
    FrameSequence sequence;
    std::vector<SlowFrame> slow;        // by time
    std::vector<NormalFrame> normal;    // those in SlowFrame::comparedWith, sorted by frame
    std::vector<CauseTotal> causes;     // largest excess first
    int64_t unexplained = 0;            // also from lostTo
    uint32_t conclusive = 0;
    uint32_t undecided = 0;             // see SlowFrame
    NameSource kernelNames = NameSource::Symbols;       // why they are undecided; Symbols if none is
    Periodicity period;                 // of all the slow frames together
    DisplayCheck display;
};

// What all its slow frames lost: what every share of the time lost is compared with.
int64_t timeLost(const SequenceBlame& blame);

struct FrameBlame
{
    std::vector<SequenceBlame> sequences;
    std::vector<CauseTotal> causes;     // of all swap chains together, without period
};

// namer is optional: see WakeChainWalker.
FrameBlame blameFrames(const Trace& trace, FrameNamer* namer = nullptr, const FrameBlameOptions& options = {});
// The same for frames that were already judged.
FrameBlame blameJudged(const Trace& trace, std::vector<FrameSequence> sequences, FrameNamer* namer = nullptr, const FrameBlameOptions& options = {});

// Who is behind a stretch of the path of a frame. Fields that do not apply keep their default.
struct SegmentCause
{
    CauseCategory category = CauseCategory::Unknown;
    uint32_t process = kNoIndex, thread = kNoIndex;
    Frame routine = 0;                  // only for Interrupt
};
SegmentCause causeOf(const Trace& trace, const ChainSegment& segment);

// CPU samples taken during a cause (indices in Trace::samples), to find what code was running. Empty for waits.
std::vector<uint32_t> causeSamples(const Trace& trace, const SlowFrame& slow, const FrameCause& cause);
}

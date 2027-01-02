#pragma once
#include "model/frame_namer.h"

#include <memory>
#include <vector>

// Where the time of a thread went, following the threads that woke it. It is the base of the explanation of slow frames.
namespace kprof
{
enum class SegmentKind : uint8_t
{
    Running,        // on CPU
    Interrupt,      // a DPC or ISR was using the CPU that the thread had or was about to get
    Ready,          // ready to run, but without a CPU
    Disk, HardFault, Gpu,
    VideoMemory,    // waiting for Windows to make memory ready in the graphics card
    FileCall,       // in a file system call that did not wait for a disk: an antivirus, a lock on the file...
    Timer,          // a sleep or a timer that the thread itself asked for
    Vsync,          // the work was done and only the refresh of the screen was missing
    Unknown
};

enum class UnknownReason : uint8_t
{
    None,
    NoRuns,             // the thread does not appear again in the capture
    MissingWake,        // who woke the thread is not recorded
    LostSwitch,         // how the thread left the CPU is not recorded: it may not even have been waiting
    Contradictory,      // the data contradict each other
    Cycle,              // the chain returns to a thread that was already waiting
    TooDeep,
    UnknownSignal,      // woken by an interrupt, with no way to know what was behind it
    NoOccupant,         // ready, but what its CPU was doing is not recorded
    NotSubmitted,       // the disk or GPU work had not been requested yet
    NoGpuData
};

// A thread reached by following wakes. Hop 0 is the starting thread.
struct ChainHop
{
    uint32_t parent = kNoIndex;     // the hop that was waiting for this one; kNoIndex in the starting one
    uint32_t thread = kNoIndex;
    uint32_t wake = kNoIndex;       // how this thread woke its parent
    uint32_t depth = 0;
    uint32_t call = kNoIndex;       // in Trace::fileCalls: the file system call that the parent was in while it waited for this one
};

// The indices refer to the Trace and are kNoIndex when they do not apply.
struct ChainSegment
{
    int64_t t0 = 0, t1 = 0;
    SegmentKind kind = SegmentKind::Unknown;
    UnknownReason reason = UnknownReason::None;
    uint32_t hop = 0;               // in WakeChain::hops
    uint32_t thread = kNoIndex;     // the one of the hop
    uint32_t occupant = kNoIndex;   // Ready: the thread that had the CPU, which can be the idle one
    uint32_t run = kNoIndex;        // Running: its own; Ready: the one of the occupant; in waits, the one that starts
                                    // when they end, whose stack says where the thread waited
    uint32_t wake = kNoIndex;       // the one that ended the wait
    uint32_t interrupt = kNoIndex;  // Interrupt: the culprit; in waits, the one that woke the thread
    uint32_t io = kNoIndex;
    uint32_t call = kNoIndex;       // FileCall: index in Trace::fileCalls
    uint32_t packet = kNoIndex;
    uint32_t memoryWait = kNoIndex; // VideoMemory: index in Graphics::memoryWaits
    uint32_t frame = kNoIndex;      // in Graphics::frames: the one being shown when the thread woke
    bool yielded = false;           // Ready: the thread gave up the CPU itself
    bool affinityKnown = false;     // Ready: see allowedCpus. If not, idleElsewhere counts any CPU, and the thread may not
                                    // have been allowed to use it
    int64_t idleElsewhere = 0;      // Ready: the longest that another CPU that it may use was idle meanwhile
    int64_t idleForbidden = 0;      // Ready: the same of the CPUs that its affinity does not allow
};

struct WakeChain
{
    std::vector<ChainSegment> segments;     // sorted and contiguous: together they cover exactly the requested range
    std::vector<ChainHop> hops;
    // Time in waits that may have ended by a timer: without the names of the kernel functions there is no way to know.
    // What the chain says about them can be wrong.
    int64_t undecided = 0;
    NameSource kernelNames = NameSource::Symbols;       // why; Symbols if undecided is 0
};

bool isKernel(const Module& module);

struct WakeChainOptions
{
    // No thread can appear twice in the same chain, so this only protects the stack of the program, which each step takes a
    // little of. Large games have chains of many workers that wait for each other.
    uint32_t maxDepth = 64;
    // How long the end of a disk or GPU operation can take to reach the interrupt that serves it.
    int64_t matchMicroseconds = 300;
};

// Follows who woke whom. With a namer it also recognizes kernel timers, whose functions only have a name with symbols;
// it only asks for names of the kernel. The trace and the namer must outlive the object. Simultaneous calls are not
// allowed.
class WakeChainWalker
{
public:
    explicit WakeChainWalker(const Trace& trace, FrameNamer* namer = nullptr, WakeChainOptions options = {});
    ~WakeChainWalker();
    WakeChainWalker(const WakeChainWalker&) = delete;
    WakeChainWalker& operator=(const WakeChainWalker&) = delete;

    WakeChain walk(uint32_t thread, int64_t t0, int64_t t1);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}

#pragma once
#include <cstdint>
#include <span>
#include <vector>

// Which thread ran on each CPU, who woke whom, and the disk operations. Times in QPC ticks.
namespace kprof
{
constexpr uint32_t kNoIndex = 0xFFFFFFFF;

enum class RunEnd : uint8_t
{
    Unknown, Waiting,
    Preempted,                      // the CPU was taken from it
    Terminated,
    Yielded                         // it offered the CPU to others, as programs do while they wait in a loop
};
// The thread could have continued, so until it runs again it is ready and not waiting.
constexpr bool leftReady(RunEnd end) { return end == RunEnd::Preempted || end == RunEnd::Yielded; }

// A thread on a CPU, from switch-in to that CPU's next context switch.
struct Run
{
    int64_t t0 = 0, t1 = 0;
    uint32_t thread = kNoIndex;     // index into Trace::threads
    uint32_t wake = kNoIndex;       // index into Schedule::wakes: what made it ready
    int32_t stack = -1;             // index into Trace::stacks: the thread at switch-in, which is where it had been waiting
    uint16_t cpu = 0;
    int8_t priority = 0;
    RunEnd end = RunEnd::Unknown;   // why it left the CPU
    uint8_t waitReason = 0;         // KWAIT_REASON, if end == Waiting
    uint8_t idleState = 0;          // only in the idle thread: how deeply the CPU was asleep at the end. 0 = barely, or unknown
};

// A thread becomes ready. With neither waker nor interrupt, the kernel itself woke it (for example, a timer serviced outside
// any recorded DPC) or the waker is unknown.
struct Wake
{
    int64_t time = 0;
    uint32_t thread = kNoIndex;     // the one woken
    uint32_t waker = kNoIndex;      // the one that was running; meaningless if interrupt is valid
    uint32_t interrupt = kNoIndex;  // index into Trace::interrupts if a DPC or ISR did the waking
    int32_t stack = -1;             // the waker's stack
    uint16_t cpu = 0;
};

enum class IoKind : uint8_t
{
    Read, Write,
    HardFault,                      // also a read, as seen by the thread that touched the memory
    Flush                           // the disk was told to store for good what was still in its cache
};
struct IoOperation
{
    int64_t t0 = 0, t1 = 0;
    uint32_t thread = kNoIndex;     // who requested it
    uint32_t bytes = 0;
    IoKind kind = IoKind::Read;
    uint32_t file = kNoIndex;       // index into Trace::files
    uint32_t disk = kNoIndex;       // number of the physical disk; unknown for a hard fault
};

// Waits are not stored but deduced: between two consecutive runs, a thread waited until
// wake.time and was then ready without a CPU. With no wake and leftReady(end), it was
// ready for the whole gap.
struct Schedule
{
    std::vector<Run> runs;                  // sorted by (cpu, t0)
    std::vector<uint32_t> cpuOffsets;       // runs of CPU c: [cpuOffsets[c], cpuOffsets[c + 1])
    std::vector<uint32_t> threadOffsets;    // same per thread, over threadRuns
    std::vector<uint32_t> threadRuns;       // indices into runs, by thread and time
    std::vector<Wake> wakes;                // by time
    std::vector<IoOperation> io;            // by t0

    std::span<const Run> ofCpu(uint32_t cpu) const
    {
        if ((size_t)cpu + 1 >= cpuOffsets.size()) return {};
        return std::span(runs).subspan(cpuOffsets[cpu], cpuOffsets[cpu + 1] - cpuOffsets[cpu]);
    }
    std::span<const uint32_t> ofThread(uint32_t thread) const
    {
        if ((size_t)thread + 1 >= threadOffsets.size()) return {};
        return std::span(threadRuns).subspan(threadOffsets[thread], threadOffsets[thread + 1] - threadOffsets[thread]);
    }
};
}

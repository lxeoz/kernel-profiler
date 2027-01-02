#pragma once
#include "model/activity.h"

#include <windows.h>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Identifies the events of the kernel and decodes their payloads, which are untrusted: the decoders return
// nullopt if the data is too short or makes no sense.
namespace kprof
{
enum class EventKind
{
    Other, Sample, SampleInterval, Stack, Dpc, Isr, ContextSwitch, ReadyThread, Process, Thread, Image,
    DiskReadStart, DiskWriteStart, DiskFlushStart, DiskRead, DiskWrite, DiskFlush, HardFault,
    CounterSample, CounterNames, CounterStatus, ProcessMemory,
    MemoryRequest,
    FileCallStart, FileCallEnd,
    FileName        // Start: the file is opened; End: it is deleted, or still open when recording stops
};

// Phase in the life of a process, thread or image. Rundowns describe what already existed when
// the capture started or what still exists when it ends.
enum class Phase { None, Start, End, RundownStart, RundownEnd };

struct EventType
{
    EventKind kind = EventKind::Other;
    Phase phase = Phase::None;
};

struct SampleEvent
{
    uint64_t ip;
    uint32_t tid;
};

// Taken every so many events of a hardware counter.
struct CounterSampleEvent
{
    uint64_t ip;
    uint32_t tid;
    uint16_t source;
};

struct CounterSourceEvent
{
    uint32_t source;
    uint32_t interval;              // events per sample
    std::string name;
};

struct CounterStatusEvent
{
    uint32_t cpu;
    bool disturbed;                 // another program wrote to some counter of that CPU
};

struct StackEvent
{
    int64_t time;                   // time of the event this stack belongs to
    uint32_t pid, tid;
    std::span<const uint64_t> addresses;    // leaf to root
};

struct StackOwnerEvent { uint32_t pid, tid; };

struct InterruptEvent
{
    int64_t begin;                  // the end is the timestamp of the event itself
    uint64_t routine;
};

struct SwitchEvent
{
    uint32_t newTid, oldTid;
    int8_t newPriority, oldPriority;
    RunEnd oldEnd;                  // why the previous thread leaves
    uint8_t waitReason;             // KWAIT_REASON of the previous thread
    uint8_t idleState;              // the deepest idle state of the CPU, if the previous thread was the idle one
};

struct ReadyEvent
{
    uint32_t tid;                   // the thread that becomes ready
    bool inDpc;                     // readied by the kernel from a DPC, not by the running thread
};

struct DiskStartEvent
{
    uint64_t irp;
    uint32_t tid;                   // the thread that requested the operation
};

struct DiskEvent
{
    uint64_t irp;
    uint32_t tid;
    uint32_t bytes;                 // 0 in a flush
    int64_t duration;               // in QPC ticks
    uint32_t disk;
    uint64_t file;                  // key of its FileNameEvent; 0 in a flush, which is of the whole disk
};

struct HardFaultEvent
{
    int64_t begin;                  // the end is the timestamp of the event itself
    uint32_t tid;
    uint32_t bytes;
    uint64_t file;
};

struct FileNameEvent
{
    uint64_t key;                   // address of a kernel structure, reused over time
    std::wstring path;
};

struct FileCallEvent
{
    uint64_t irp;                   // the same as in the event of its end
    uint64_t object;                // the open file: the event of its opening has the path
    uint64_t key;                   // key of its FileNameEvent; 0 when opening
    uint32_t tid;
    uint32_t bytes;
    FileCallKind kind;
    std::wstring path;              // only when opening
};

struct FileCallEndEvent
{
    uint64_t irp;
    uint32_t status;                // NTSTATUS
};

struct MemoryRequestEvent
{
    uint64_t address, bytes;
    uint32_t pid;
    bool commits, frees;            // neither of them: it only reserves addresses
};

struct ProcessEvent
{
    uint32_t pid;
    uint32_t parent;
    uint32_t exitCode;              // only when it ends
    std::string name;               // empty if the event does not include it
    std::string service;            // of an svchost.exe that says in its command line the only service it is for: the short name
};

struct ThreadEvent
{
    uint32_t pid, tid;
    std::string name;               // empty if the thread has no name
    // The rest is only known in the layout that Windows has used since 7.
    uint64_t affinity = 0;          // CPUs of its processor group that it can run on; 0 = unknown
    uint64_t start = 0;             // address of the function it starts in; 0 = unknown
    uint32_t serviceTag = 0;        // number of the service that it works for, within its process; 0 = none or unknown
    std::optional<int8_t> basePriority;
};

struct ImageEvent
{
    uint64_t base;
    uint32_t size;
    uint32_t pid;
    uint32_t timeDateStamp;
    std::wstring path;
};

using Payload = std::span<const uint8_t>;

EventType classifyEvent(const GUID& provider, uint8_t opcode);

std::optional<SampleEvent> decodeSample(Payload data);
std::optional<uint32_t> decodeSampleInterval(Payload data);     // in units of 100 ns
std::optional<CounterSampleEvent> decodeCounterSample(Payload data);
std::optional<CounterSourceEvent> decodeCounterSource(Payload data);    // the interval event of a counter
std::vector<std::string> decodeCounterNames(Payload data);      // in the order of the readings; empty if damaged
std::optional<CounterStatusEvent> decodeCounterStatus(Payload data);
// The addresses are stored in `room`, which can be reused for the next stack: a trace has millions of them.
std::optional<StackEvent> decodeStack(Payload data, std::vector<uint64_t>& room);
std::optional<StackOwnerEvent> decodeStackOwner(Payload data);  // only whose stack it is
std::optional<InterruptEvent> decodeInterrupt(Payload data);    // DPC and ISR
std::optional<SwitchEvent> decodeContextSwitch(Payload data);
std::optional<ReadyEvent> decodeReadyThread(Payload data);
std::optional<DiskStartEvent> decodeDiskStart(Payload data);
std::optional<DiskEvent> decodeDisk(Payload data);
std::optional<DiskEvent> decodeDiskFlush(Payload data);
std::optional<HardFaultEvent> decodeHardFault(Payload data);
std::optional<FileNameEvent> decodeFileName(Payload data);
std::optional<FileCallEvent> decodeFileCall(Payload data, uint8_t opcode);
std::optional<FileCallEndEvent> decodeFileCallEnd(Payload data);
std::optional<MemoryRequestEvent> decodeMemoryRequest(Payload data);
std::optional<ProcessEvent> decodeProcess(Payload data, uint8_t version);
std::optional<ThreadEvent> decodeThread(Payload data, uint8_t version);
std::optional<ImageEvent> decodeImage(Payload data);
}

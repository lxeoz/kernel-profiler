#include "trace/kernel_events.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "trace/clean_text.h"
#include "trace/payload_reader.h"

#include <cstring>

namespace kprof
{
namespace
{
// The kernel writes the process name in the system code page.
std::string ansiToUtf8(const std::string& text)
{
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_ACP, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring wide(size, L'\0');
    MultiByteToWideChar(CP_ACP, 0, text.data(), (int)text.size(), wide.data(), size);
    return narrow(wide);
}

// "svchost.exe -k netsvcs -p -s Schedule" -> "Schedule"; empty if it does not name one.
std::string serviceIn(std::string_view commandLine)
{
    constexpr std::string_view kService = " -s ";
    constexpr size_t kLongest = 256;
    const size_t at = commandLine.find(kService);
    if (at == std::string_view::npos) return {};
    const std::string_view rest = commandLine.substr(at + kService.size());
    return cleanText(rest.substr(0, rest.find(' ')), kLongest);
}

EventType classifyPerfInfo(uint8_t opcode)
{
    switch (opcode)
    {
    case source::kernel_event::SampledProfile: return { EventKind::Sample };
    case 47: return { EventKind::CounterSample };
    case 48: return { EventKind::CounterNames };
    case 49: return { EventKind::CounterStatus };
    case 66:                                        // threaded DPC
    case 68:
    case 69: return { EventKind::Dpc };             // timer DPC
    case 50:                                        // ISR of a message-signaled interrupt (MSI or MSI-X)
    case 67: return { EventKind::Isr };             // ISR of a line-based interrupt
    case 72:
    case 73:
    case 74: return { EventKind::SampleInterval };
    default: return {};
    }
}

EventType classifyThread(uint8_t opcode)
{
    switch (opcode)
    {
    case 1: return { EventKind::Thread, Phase::Start };
    case 2: return { EventKind::Thread, Phase::End };
    case 3: return { EventKind::Thread, Phase::RundownStart };
    case 4: return { EventKind::Thread, Phase::RundownEnd };
    case source::kernel_event::ContextSwitch: return { EventKind::ContextSwitch };
    case source::kernel_event::ReadyThread: return { EventKind::ReadyThread };
    default: return {};
    }
}

EventType classifyDiskIo(uint8_t opcode)
{
    switch (opcode)
    {
    case 10: return { EventKind::DiskRead };
    case 11: return { EventKind::DiskWrite };
    case 12: return { EventKind::DiskReadStart };
    case 13: return { EventKind::DiskWriteStart };
    case 14: return { EventKind::DiskFlush };
    case 15: return { EventKind::DiskFlushStart };
    default: return {};
    }
}

std::optional<FileCallKind> fileCallKind(uint8_t opcode)
{
    switch (opcode)
    {
    case 64: return FileCallKind::Open;
    case 65:                                        // the program has closed it
    case 66: return FileCallKind::Close;            // Windows has too
    case 67: return FileCallKind::Read;
    case 68: return FileCallKind::Write;
    case 69:
    case 70:
    case 71: return FileCallKind::Change;           // set, delete and rename
    case 72: return FileCallKind::List;
    case 73: return FileCallKind::Flush;
    case 74: return FileCallKind::Query;
    case 75: return FileCallKind::Control;
    default: return std::nullopt;                   // such as 77, which waits for a folder to change and can last for hours
    }
}

EventType classifyFileIo(uint8_t opcode)
{
    switch (opcode)
    {
    case 0:
    case 32: return { EventKind::FileName, Phase::Start };
    case 35:                                        // deleted
    case 36: return { EventKind::FileName, Phase::End };    // the list of open files
    case 76: return { EventKind::FileCallEnd };
    default: return { fileCallKind(opcode) ? EventKind::FileCallStart : EventKind::Other };
    }
}

EventType classifyProcess(uint8_t opcode)
{
    switch (opcode)
    {
    case 1: return { EventKind::Process, Phase::Start };
    case 2: return { EventKind::Process, Phase::End };
    case 3: return { EventKind::Process, Phase::RundownStart };
    case 4: return { EventKind::Process, Phase::RundownEnd };
    default: return {};
    }
}

EventType classifyImage(uint8_t opcode)
{
    switch (opcode)
    {
    case 10: return { EventKind::Image, Phase::Start };
    case 2: return { EventKind::Image, Phase::End };
    case 3: return { EventKind::Image, Phase::RundownStart };
    case 4: return { EventKind::Image, Phase::RundownEnd };
    default: return {};
    }
}

EventType classifyPageFault(uint8_t opcode)
{
    switch (opcode)
    {
    case 32: return { EventKind::HardFault };
    case source::kernel_event::VirtualAlloc:
    case 99: return { EventKind::MemoryRequest };   // memory is freed
    case 125: return { EventKind::ProcessMemory };
    default: return {};
    }
}

// The state alone is not enough: if the wait is satisfied while the thread is leaving the CPU, the
// thread leaves as ready although it had blocked. The reason tells whether it was preempted or
// yielded the CPU on its own.
RunEnd endOf(uint8_t state, uint8_t reason)
{
    enum { Ready = 1, Running = 2, Standby = 3, Terminated = 4, Waiting = 5, DeferredReady = 7, WaitingForSwap = 9 };
    enum { QuantumEnd = 30, DispatchInterrupt = 31, Preempted = 32, YieldExecution = 33 };

    switch (state)
    {
    case Terminated: return RunEnd::Terminated;
    case Waiting:
    case WaitingForSwap: return RunEnd::Waiting;
    case Ready:
    case Running:
    case Standby:
    case DeferredReady:
        if (reason == YieldExecution) return RunEnd::Yielded;
        return reason >= QuantumEnd && reason <= Preempted ? RunEnd::Preempted : RunEnd::Waiting;
    default: return RunEnd::Unknown;
    }
}
}

EventType classifyEvent(const GUID& provider, uint8_t opcode)
{
    if (provider == source::PerfInfo) return classifyPerfInfo(opcode);
    if (provider == source::Thread) return classifyThread(opcode);
    if (provider == source::StackWalk) return { opcode == 32 ? EventKind::Stack : EventKind::Other };
    if (provider == source::Image) return classifyImage(opcode);
    if (provider == source::Process) return classifyProcess(opcode);
    if (provider == source::DiskIo) return classifyDiskIo(opcode);
    if (provider == source::FileIo) return classifyFileIo(opcode);
    if (provider == source::PageFault) return classifyPageFault(opcode);
    return {};
}

std::optional<SampleEvent> decodeSample(Payload data)
{
    Reader in(data);
    SampleEvent event{};
    event.ip = in.get<uint64_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<uint32_t> decodeSampleInterval(Payload data)
{
    Reader in(data);
    uint32_t source = in.get<uint32_t>(), interval = in.get<uint32_t>();
    // Source 0 is the timer; the others are hardware counters.
    if (!in.ok() || source != 0 || interval == 0) return std::nullopt;
    return interval;
}

std::optional<CounterSampleEvent> decodeCounterSample(Payload data)
{
    Reader in(data);
    CounterSampleEvent event{};
    event.ip = in.get<uint64_t>();
    event.tid = in.get<uint32_t>();
    event.source = in.get<uint16_t>();
    // Source 0 is the timer, whose samples also come as EventKind::Sample.
    if (!in.ok() || event.source == 0) return std::nullopt;
    return event;
}

std::optional<CounterSourceEvent> decodeCounterSource(Payload data)
{
    Reader in(data);
    CounterSourceEvent event{};
    event.source = in.get<uint32_t>();
    event.interval = in.get<uint32_t>();
    in.skip(4);                         // previous interval
    if (!in.ok() || event.source == 0) return std::nullopt;
    event.name = narrow(in.wide());
    return event;
}

std::vector<std::string> decodeCounterNames(Payload data)
{
    constexpr uint32_t kMost = 64;      // far more than any processor has
    Reader in(data);
    const uint32_t count = in.get<uint32_t>();
    if (count > kMost) return {};
    std::vector<std::string> names;
    for (uint32_t i = 0; i < count; ++i)
    {
        names.push_back(narrow(in.wide()));
        if (names.back().empty()) return {};
    }
    return names;
}

std::optional<CounterStatusEvent> decodeCounterStatus(Payload data)
{
    Reader in(data);
    CounterStatusEvent event{ in.get<uint32_t>(), false };
    const uint32_t count = in.get<uint32_t>();
    for (uint32_t i = 0; i < count && in.ok(); ++i)
    {
        in.skip(4);                     // source
        event.disturbed |= in.get<uint64_t>() != 0;     // until when it was right; 0 = always
    }
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<StackEvent> decodeStack(Payload data, std::vector<uint64_t>& room)
{
    Reader in(data);
    StackEvent event{};
    event.time = in.get<int64_t>();
    event.pid = in.get<uint32_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    // Copied all at once. An incomplete address at the end is ignored.
    room.resize(in.left() / sizeof(uint64_t));
    if (!room.empty()) memcpy(room.data(), in.rest().data(), room.size() * sizeof(uint64_t));
    event.addresses = room;
    return event;
}

std::optional<StackOwnerEvent> decodeStackOwner(Payload data)
{
    Reader in(data);
    StackOwnerEvent event{};
    in.skip(8);
    event.pid = in.get<uint32_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<InterruptEvent> decodeInterrupt(Payload data)
{
    Reader in(data);
    InterruptEvent event{};
    event.begin = in.get<int64_t>();
    event.routine = in.get<uint64_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<SwitchEvent> decodeContextSwitch(Payload data)
{
    Reader in(data);
    SwitchEvent event{};
    event.newTid = in.get<uint32_t>();
    event.oldTid = in.get<uint32_t>();
    event.newPriority = in.get<int8_t>();
    event.oldPriority = in.get<int8_t>();
    event.idleState = in.get<uint8_t>();
    in.skip(1);                         // reserved
    event.waitReason = in.get<uint8_t>();
    in.skip(1);                         // wait mode
    uint8_t state = in.get<uint8_t>();
    if (!in.ok()) return std::nullopt;
    event.oldEnd = endOf(state, event.waitReason);
    return event;
}

std::optional<ReadyEvent> decodeReadyThread(Payload data)
{
    constexpr uint8_t kInDpc = 1;

    Reader in(data);
    ReadyEvent event{};
    event.tid = in.get<uint32_t>();
    in.skip(2);                         // priority adjustment reason and increment
    event.inDpc = in.get<uint8_t>() & kInDpc;
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<DiskStartEvent> decodeDiskStart(Payload data)
{
    Reader in(data);
    DiskStartEvent event{};
    event.irp = in.get<uint64_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<DiskEvent> decodeDisk(Payload data)
{
    Reader in(data);
    DiskEvent event{};
    event.disk = in.get<uint32_t>();
    in.skip(4);                         // IRP flags
    event.bytes = in.get<uint32_t>();
    in.skip(4 + 8);                     // reserved and offset
    event.file = in.get<uint64_t>();
    event.irp = in.get<uint64_t>();
    event.duration = in.get<int64_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<DiskEvent> decodeDiskFlush(Payload data)
{
    Reader in(data);
    DiskEvent event{};
    event.disk = in.get<uint32_t>();
    in.skip(4);                         // IRP flags
    event.duration = in.get<int64_t>();
    event.irp = in.get<uint64_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<FileNameEvent> decodeFileName(Payload data)
{
    Reader in(data);
    FileNameEvent event{};
    event.key = in.get<uint64_t>();
    if (!in.ok()) return std::nullopt;
    event.path = in.wide();
    return event;
}

std::optional<HardFaultEvent> decodeHardFault(Payload data)
{
    Reader in(data);
    HardFaultEvent event{};
    event.begin = in.get<int64_t>();
    in.skip(8 + 8);                     // offset and virtual address
    event.file = in.get<uint64_t>();
    event.tid = in.get<uint32_t>();
    event.bytes = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<FileCallEvent> decodeFileCall(Payload data, uint8_t opcode)
{
    const auto kind = fileCallKind(opcode);
    if (!kind) return std::nullopt;
    Reader in(data);
    FileCallEvent event{};
    event.kind = *kind;
    const bool transfer = event.kind == FileCallKind::Read || event.kind == FileCallKind::Write;
    if (transfer) in.skip(8);           // offset
    event.irp = in.get<uint64_t>();
    event.object = in.get<uint64_t>();
    if (event.kind != FileCallKind::Open) event.key = in.get<uint64_t>();
    if (event.kind == FileCallKind::Change || event.kind == FileCallKind::Query || event.kind == FileCallKind::Control) in.skip(8);
    event.tid = in.get<uint32_t>();
    if (transfer) event.bytes = in.get<uint32_t>();
    if (event.kind == FileCallKind::Open) in.skip(4 + 4 + 4);       // options, attributes and sharing
    if (!in.ok()) return std::nullopt;
    if (event.kind == FileCallKind::Open) event.path = in.wide();
    return event;
}

std::optional<FileCallEndEvent> decodeFileCallEnd(Payload data)
{
    Reader in(data);
    FileCallEndEvent event{};
    event.irp = in.get<uint64_t>();
    in.skip(8);                         // depends on the call
    event.status = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    return event;
}

std::optional<MemoryRequestEvent> decodeMemoryRequest(Payload data)
{
    constexpr uint32_t kCommit = 0x1000, kDecommit = 0x4000, kRelease = 0x8000;
    Reader in(data);
    MemoryRequestEvent event{};
    event.address = in.get<uint64_t>();
    event.bytes = in.get<uint64_t>();
    event.pid = in.get<uint32_t>();
    const uint32_t flags = in.get<uint32_t>();
    if (!in.ok() || event.bytes > UINT64_MAX - event.address) return std::nullopt;
    event.commits = flags & kCommit;
    event.frees = flags & (kDecommit | kRelease);
    return event;
}

std::optional<ProcessEvent> decodeProcess(Payload data, uint8_t version)
{
    if (version < 3) return std::nullopt;       // the format was different before Windows 7
    Reader in(data);
    ProcessEvent event{};
    in.skip(8);                         // unique key
    event.pid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;

    event.parent = in.get<uint32_t>();
    in.skip(4);                         // session
    event.exitCode = in.get<uint32_t>();
    in.skip(8);                         // page table
    if (version >= 4) in.skip(4);       // flags
    in.skipAccount();
    event.name = ansiToUtf8(in.ansi());
    if (equalsNoCase(event.name, "svchost.exe")) event.service = serviceIn(narrow(in.wide()));
    return event;
}

std::optional<ThreadEvent> decodeThread(Payload data, uint8_t version)
{
    Reader in(data);
    ThreadEvent event{};
    event.pid = in.get<uint32_t>();
    event.tid = in.get<uint32_t>();
    if (!in.ok()) return std::nullopt;
    if (version < 3) return event;      // before Windows 7 it had other fields in the same places
    in.skip(4 * 8);                     // stacks
    const auto affinity = in.get<uint64_t>(), start = in.get<uint64_t>();
    in.skip(8);                         // TEB
    const auto serviceTag = in.get<uint32_t>();
    const auto basePriority = in.get<int8_t>();
    in.skip(3);                         // priorities for memory and disk, flags
    if (!in.ok()) return event;
    event.affinity = affinity;
    event.start = start;
    event.serviceTag = serviceTag;
    constexpr int8_t kHighest = 31;
    if (basePriority >= 0 && basePriority <= kHighest) event.basePriority = basePriority;
    event.name = narrow(in.wide());
    return event;
}

std::optional<ImageEvent> decodeImage(Payload data)
{
    Reader in(data);
    ImageEvent event{};
    event.base = in.get<uint64_t>();
    uint64_t size = in.get<uint64_t>();
    event.pid = in.get<uint32_t>();
    in.skip(4);                         // checksum
    event.timeDateStamp = in.get<uint32_t>();
    in.skip(4 + 8 + 16);                // signature, default base, reserved
    // An RVA has 32 bits, and an image cannot wrap around the address space.
    if (!in.ok() || size == 0 || size > UINT32_MAX || event.base > UINT64_MAX - size) return std::nullopt;
    event.size = (uint32_t)size;
    event.path = in.wide();
    return event;
}
}

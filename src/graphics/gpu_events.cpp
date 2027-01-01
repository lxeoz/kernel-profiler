#include "graphics/gpu_events.h"
#include "base/event_sources.h"
#include "base/text.h"

#include <algorithm>
#include <cstring>

namespace kprof
{
namespace
{
enum EventId : USHORT
{
    DeviceStart = 27, DeviceStop = 28, DeviceRundown = 29,
    ContextStart = 30, ContextStop = 31, ContextRundown = 32,
    AllocationStart = 33, AllocationStop = 34, AllocationRundown = 35,
    DmaStart = 175, DmaInterrupt = 177, PacketQueued = 178, PacketDone = 180,
    QueueWaits = 244,
    NodeMetadata = 250,
    ThreadWaits = 297, ThreadWoken = 300,
    ResidencyStart = 338, ResidencyStop = 339, VideoMemoryUsage = 367,
    HwQueueStart = 422, HwQueueStop = 423, HwQueueRundown = 424,
    GpuSchedulingLog = 432,
    HwPacketSubmitted = 450, HwPacketDone = 451,
};

// First fields of each event, from the manifest of the provider. New versions only add fields at the end, so it is enough to
// require a minimum version and that these fit.
#pragma pack(push, 1)
struct Device { static constexpr UCHAR version = 2; uint64_t process, adapter; uint32_t clientType; uint64_t device; };
struct Allocation { static constexpr UCHAR version = 3; uint64_t process, device, adapter; };
struct Context
{
    static constexpr UCHAR version = 0;
    uint64_t device;
    uint32_t node, affinity, dmaSize, dmaSegments, dmaPrivateSize, allocations, patches, flags;
    uint64_t context;
};
struct HwQueue { static constexpr UCHAR version = 0; uint64_t context, gpuHandle, queue; };
struct Node { static constexpr UCHAR version = 0; uint64_t adapter; uint32_t node, engineType; };    // the name follows
struct Queued
{
    static constexpr UCHAR version = 1;
    uint64_t queue;
    uint32_t type, sequence;
    uint64_t dmaSize;
    uint32_t allocations, patches, isPresent;
    uint64_t dmaBuffer, packet, fence;
};
struct DmaBegin
{
    static constexpr UCHAR version = 1;
    uint64_t context, packet;
    uint32_t type;
    uint64_t submission;
    uint32_t sequence;
};
struct DmaEnd { static constexpr UCHAR version = 1; uint64_t context; uint32_t type; uint64_t completion; uint32_t sequence; };
struct HwPacket { static constexpr UCHAR version = 0; uint64_t queue, fence; };
struct GpuLog                                                                   // the entries follow
{
    static constexpr UCHAR version = 0;
    uint64_t adapter;
    uint32_t node, engine;
    SchedulingLog::ClockPair first, second;
    uint32_t size;
};
struct Done { static constexpr UCHAR version = 0; uint64_t queue; uint32_t type, sequence; };
struct QueueWait
{
    static constexpr UCHAR version = 2;
    uint64_t queue;
    uint32_t sequence, flags;
    uint64_t object, value, packet, fence;
};
// Both events hold lists. This is their layout with a single element. With more, they do not say which one was waited for.
struct ThreadWait { static constexpr UCHAR version = 0; uint64_t device; uint32_t count; uint64_t object, value; };
struct Woken { static constexpr UCHAR version = 1; uint64_t event; uint32_t count; uint64_t value, object; uint32_t flags; uint64_t fence; };
struct Residency { static constexpr UCHAR version = 0; uint64_t pagingQueue, fence; };
struct ResidencyAnswer { static constexpr UCHAR version = 0; uint32_t status; uint64_t toTrim, value; };
struct Usage { static constexpr UCHAR version = 0; uint64_t now, before; };
#pragma pack(pop)
static_assert(sizeof(QueueWait) == 48 && sizeof(ThreadWait) == 28 && sizeof(Woken) == 40 && sizeof(ResidencyAnswer) == 20);
constexpr uint32_t kWaitPacket = 4;                 // type of PacketDone
constexpr uint32_t kPending = 0x103;                // STATUS_PENDING: the memory is not ready yet
static_assert(sizeof(Queued) == 60 && sizeof(Context) == 48 && sizeof(GpuLog) == 52);

template <class Payload>
bool read(const EVENT_RECORD& record, Payload& payload)
{
    if (record.EventHeader.EventDescriptor.Version < Payload::version || record.UserDataLength < sizeof payload) return false;
    memcpy(&payload, record.UserData, sizeof payload);
    return true;
}

std::span<const std::byte> rest(const EVENT_RECORD& record, size_t from)
{
    return std::span(static_cast<const std::byte*>(record.UserData), record.UserDataLength).subspan(from);
}

std::string nodeName(const EVENT_RECORD& record, uint32_t engineType)
{
    // The driver may not give a name. Without one, use the type of the engine.
    auto bytes = rest(record, sizeof(Node));
    std::wstring name(bytes.size() / sizeof(wchar_t), L'\0');
    memcpy(name.data(), bytes.data(), name.size() * sizeof(wchar_t));
    name.resize(std::min(name.find(L'\0'), name.size()));
    if (!name.empty()) return narrow(name);

    constexpr const char* kTypes[] = { "Other", "3D", "Video Decode", "Video Encode", "Video Processing", "Scene Assembly", "Copy", "Overlay", "Crypto" };
    return engineType < std::size(kTypes) ? kTypes[engineType] : "";
}
}

void decodeGpuEvent(const EVENT_RECORD& record, GpuTimeline& timeline, MemoryWaits& memory)
{
    if (!IsEqualGUID(record.EventHeader.ProviderId, source::DxgKrnl)) return;
    // A 32-bit kernel uses other sizes.
    if (record.EventHeader.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER) return;
    const int64_t time = record.EventHeader.TimeStamp.QuadPart;
    const uint32_t pid = record.EventHeader.ProcessId, tid = record.EventHeader.ThreadId;

    switch (record.EventHeader.EventDescriptor.Id)
    {
    case DeviceStart: case DeviceRundown:
        if (Device e; read(record, e)) timeline.onDevice(e.device, e.adapter);
        break;
    case DeviceStop:
        if (Device e; read(record, e)) timeline.onDeviceEnd(e.device);
        break;
    case AllocationStart: case AllocationStop: case AllocationRundown:
        // These also tell the adapter of a device that existed before the capture.
        if (Allocation e; read(record, e) && e.device) timeline.onDevice(e.device, e.adapter);
        break;
    case ContextStart:
        if (Context e; read(record, e)) timeline.onContext(e.context, e.device, e.node, pid);
        break;
    case ContextRundown:    // logged by the process that asked for the rundown, not by the owner of the context
        if (Context e; read(record, e)) timeline.onContext(e.context, e.device, e.node, GpuTimeline::kUnknownPid);
        break;
    case ContextStop:
        if (Context e; read(record, e)) timeline.onContextEnd(e.context);
        break;
    case HwQueueStart: case HwQueueRundown:
        if (HwQueue e; read(record, e)) timeline.onHwQueue(e.context, e.gpuHandle, e.queue);
        break;
    case HwQueueStop:
        if (HwQueue e; read(record, e)) timeline.onHwQueueEnd(e.queue);
        break;
    case NodeMetadata:
        if (Node e; read(record, e)) timeline.onNodeName(e.adapter, e.node, nodeName(record, e.engineType));
        break;
    case PacketQueued:
        if (Queued e; read(record, e)) timeline.onQueued(e.queue, e.sequence, e.fence, pid, time);
        break;
    case ResidencyStart:
        if (Residency e; read(record, e)) memory.onRequest(tid, e.fence);
        break;
    case VideoMemoryUsage:
        if (Usage e; read(record, e) && e.now > e.before) memory.onGrowth(tid, e.now - e.before);
        break;
    case ResidencyStop:
        if (ResidencyAnswer e; read(record, e)) memory.onAnswer(tid, e.status == kPending, e.value, time);
        break;
    case ThreadWaits:
        if (ThreadWait e; read(record, e) && e.count == 1) memory.onThreadWaits(pid, tid, e.object, e.value, time);
        break;
    case ThreadWoken:
        if (Woken e; read(record, e) && e.count == 1) memory.onReached(e.object, e.fence, e.value, time);
        break;
    case QueueWaits:
        if (QueueWait e; read(record, e)) memory.onQueueWaits(pid, e.queue, e.sequence, e.fence, e.value, time);
        break;
    case PacketDone:
        if (Done e; read(record, e) && e.type == kWaitPacket)
            if (const auto wait = memory.onQueueGoesOn(e.queue, e.sequence, timeline.idleSince(e.queue), time)) timeline.onMemoryReady(e.queue, *wait, time);
        break;
    // Sequence 0 is a notice of the scheduler (end of a time slice, preemption), not work.
    case DmaStart:
        if (DmaBegin e; read(record, e) && e.sequence) timeline.onDmaStart(e.context, e.sequence, time);
        break;
    case DmaInterrupt:      // rather than DmaPacket/Stop, which arrives later
        if (DmaEnd e; read(record, e) && e.sequence) timeline.onDmaEnd(e.context, e.sequence, time);
        break;
    case HwPacketSubmitted:
        if (HwPacket e; read(record, e)) timeline.onHwSubmit(e.queue, e.fence, time);
        break;
    case HwPacketDone:
        if (HwPacket e; read(record, e)) timeline.onHwDone(e.queue, e.fence, time);
        break;
    case GpuSchedulingLog:
        if (GpuLog e; read(record, e))
        {
            auto entries = rest(record, sizeof e);
            timeline.log().add({ e.adapter, e.node }, e.first, e.second, entries.first(std::min<size_t>(e.size, entries.size())));
        }
        break;
    }
}
}

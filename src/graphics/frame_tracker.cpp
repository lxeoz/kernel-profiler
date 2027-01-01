#include "graphics/frame_tracker.h"
#include "base/event_sources.h"

#include <PresentData/PresentMonTraceConsumer.hpp>
#include <PresentData/ETW/Microsoft_Windows_D3D9.h>
#include <PresentData/ETW/Microsoft_Windows_Dwm_Core.h>
#include <PresentData/ETW/Microsoft_Windows_DXGI.h>
#include <PresentData/ETW/Microsoft_Windows_DxgKrnl.h>
#include <PresentData/ETW/Microsoft_Windows_Win32k.h>
#include <PresentData/ETW/Intel_PresentMon.h>
#include <algorithm>
#include <cstring>
#include <exception>
#include <map>
#include <set>

namespace kprof
{
namespace
{
// Each flip event says which screen it is for, but the library does not keep it. These are the first fields of both events on
// a 64-bit kernel.
#pragma pack(push, 1)
struct Flip { uint64_t adapter; uint32_t source, sequence; };
struct PlaneFlip { uint64_t adapter; uint32_t source, layer; uint64_t sequence; };      // the submit sequence is in the high 32 bits
#pragma pack(pop)

template <class Event> Event startOf(const EVENT_RECORD& record)
{
    Event event{};
    if (record.UserDataLength >= sizeof event) memcpy(&event, record.UserData, sizeof event);
    return event;
}

void noteScreen(PMTraceConsumer& consumer, const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const USHORT id = header.EventDescriptor.Id;
    const bool plane = id == Microsoft_Windows_DxgKrnl::MMIOFlipMultiPlaneOverlay_Info::Id;
    if ((!plane && id != Microsoft_Windows_DxgKrnl::MMIOFlip_Info::Id) || (header.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER)) return;
    Flip flip{};
    if (plane)
    {
        const PlaneFlip of = startOf<PlaneFlip>(record);
        flip = { of.adapter, of.source, (uint32_t)(of.sequence >> 32) };
    }
    else flip = startOf<Flip>(record);
    if (!flip.adapter || !flip.sequence) return;
    if (const auto present = consumer.FindPresentBySubmitSequence(flip.sequence)) present->FlipAdapter = flip.adapter, present->FlipVidPnSourceId = flip.source;
}

void toDxgKrnl(PMTraceConsumer& consumer, EVENT_RECORD& record)
{
    noteScreen(consumer, record);           // first, because the next call may complete the frame
    consumer.HandleDXGKEvent(&record);
}
void toDxgi(PMTraceConsumer& consumer, EVENT_RECORD& record) { consumer.HandleDXGIEvent(&record); }
void toD3D9(PMTraceConsumer& consumer, EVENT_RECORD& record) { consumer.HandleD3D9Event(&record); }
void toWin32k(PMTraceConsumer& consumer, EVENT_RECORD& record) { consumer.HandleWin32kEvent(&record); }
void toDwm(PMTraceConsumer& consumer, EVENT_RECORD& record) { consumer.HandleDWMEvent(&record); }
void toNvidia(PMTraceConsumer& consumer, EVENT_RECORD& record)
{
    consumer.mNvTraceConsumer.HandleNvidiaDisplayDriverEvent(&record, &consumer);
}

void toFrameTypes(PMTraceConsumer& consumer, EVENT_RECORD& record)
{
    // The library reads the fields of these events without checking the size of the data.
    namespace Event = Intel_PresentMon;
    const EVENT_DESCRIPTOR& descriptor = record.EventHeader.EventDescriptor;
    const bool first = descriptor.Version == 0;
    size_t needed = 0;
    if (descriptor.Id == Event::PresentFrameType_Info::Id) needed = first ? sizeof(Event::PresentFrameType_Info_Props) : sizeof(Event::PresentFrameType_Info_2_Props);
    else if (descriptor.Id == Event::FlipFrameType_Info::Id) needed = first ? sizeof(Event::FlipFrameType_Info_Props) : sizeof(Event::FlipFrameType_Info_2_Props);
    if (needed && descriptor.Version <= 1 && record.UserDataLength >= needed) consumer.HandleIntelPresentMonEvent(&record);
}

using Handler = void (*)(PMTraceConsumer&, EVENT_RECORD&);
struct Route { GUID provider; Handler handler; };
const Route kRoutes[] = {
    { Microsoft_Windows_DxgKrnl::GUID, toDxgKrnl },     // first, because it has the most events
    { Microsoft_Windows_DXGI::GUID, toDxgi },
    { Microsoft_Windows_Win32k::GUID, toWin32k },
    { Microsoft_Windows_Dwm_Core::GUID, toDwm },
    { Microsoft_Windows_D3D9::GUID, toD3D9 },
    { source::NvidiaDisplay, toNvidia },                // the delay that the driver adds to a flip
    { Intel_PresentMon::GUID, toFrameTypes },           // which frames were generated
};

Handler handlerOf(const GUID& provider)
{
    auto route = std::ranges::find_if(kRoutes, [&](const Route& r) { return IsEqualGUID(r.provider, provider); });
    return route != std::end(kRoutes) ? route->handler : nullptr;
}

PresentMode modeOf(::PresentMode mode)
{
    switch (mode)
    {
    case ::PresentMode::Hardware_Legacy_Flip: return PresentMode::LegacyFlip;
    case ::PresentMode::Hardware_Legacy_Copy_To_Front_Buffer: return PresentMode::LegacyCopy;
    case ::PresentMode::Hardware_Independent_Flip: return PresentMode::IndependentFlip;
    case ::PresentMode::Composed_Flip: return PresentMode::ComposedFlip;
    case ::PresentMode::Composed_Copy_GPU_GDI: return PresentMode::ComposedCopyGpu;
    case ::PresentMode::Composed_Copy_CPU_GDI: return PresentMode::ComposedCopyCpu;
    case ::PresentMode::Hardware_Composed_Independent_Flip: return PresentMode::HardwareComposed;
    default: return PresentMode::Unknown;
    }
}

PresentApi apiOf(::Runtime runtime)
{
    switch (runtime)
    {
    case ::Runtime::DXGI: return PresentApi::Dxgi;
    case ::Runtime::D3D9: return PresentApi::D3D9;
    default: return PresentApi::Other;
    }
}

FrameOrigin originOf(::FrameType type)
{
    switch (type)
    {
    case ::FrameType::Application: return FrameOrigin::Rendered;
    case ::FrameType::Repeated: return FrameOrigin::Repeated;
    case ::FrameType::Intel_XEFG: return FrameOrigin::GeneratedXess;
    case ::FrameType::AMD_AFMF: return FrameOrigin::GeneratedAfmf;
    case ::FrameType::AMD_FSR_FG: return FrameOrigin::GeneratedFsr;
    default: return FrameOrigin::NotSaid;
    }
}

// A generated image either has a Present of its own, which says what it is, or was added by the driver to a frame of the game.
void convertDisplays(const PresentEvent& present, TrackedFrame& tracked)
{
    GameFrame& frame = tracked.frame;
    frame.origin = originOf(present.PresentFrameType);
    for (const auto& [type, time] : present.Displayed)
    {
        if (!time) continue;
        const FrameOrigin origin = originOf(type);
        if (present.DisplayedViaFlipFrameType && isGenerated(origin))
        {
            tracked.generated.push_back({ .shown = int64_t(time), .origin = origin });
            frame.origin = FrameOrigin::Rendered;
        }
        else if (!frame.shown) frame.shown = int64_t(time);
    }
}

TrackedFrame convert(const PresentEvent& present)
{
    TrackedFrame tracked;
    GameFrame& frame = tracked.frame;
    frame.process = present.ProcessId;
    frame.thread = present.ThreadId;
    frame.swapChain = present.SwapChainAddress;
    frame.presentStart = int64_t(present.PresentStartTime);
    if (present.TimeInPresent) frame.presentEnd = frame.presentStart + int64_t(present.TimeInPresent);
    convertDisplays(present, tracked);
    frame.mode = modeOf(present.PresentMode);
    frame.api = apiOf(present.Runtime);
    frame.dropped = present.FinalState != PresentResult::Presented;
    frame.tearing = present.SupportsTearing;
    if (present.SyncInterval >= 0 && present.SyncInterval <= 4) frame.syncInterval = int8_t(present.SyncInterval);
    tracked.submitted = int64_t(present.QueueSubmitTime);
    tracked.screenAdapter = present.FlipAdapter;
    tracked.screenSource = present.FlipVidPnSourceId;
    // A frame that the library lost track of on its way to the screen is not a dropped one.
    if (present.IsLost) frame.dropped = false;
    tracked.complete = !present.PresentFailed && !present.WaitingForPresentStop && (!present.IsLost || present.TimeInPresent);
    return tracked;
}
}

struct FrameTracker::State
{
    // Frames stay in the library until mDeferralTimeLimit, in case later events say more about them. With too little room,
    // those of a game at thousands of FPS would be lost.
    static constexpr uint32_t kFramesWaiting = 16384;

    PMTraceConsumer consumer{ kFramesWaiting };
    std::vector<std::shared_ptr<PresentEvent>> ready;
    std::vector<TrackedFrame> frames;
    std::set<uint32_t> compositors;     // PIDs of dwm.exe, one per user session

    // The compositor flips from the kernel, but sometimes it also presents through DXGI on the same thread, for something other
    // than the screen. Taking that for its next frame would make the flip in progress look lost, along with the frames of every
    // program in it.
    bool isStray(const EVENT_HEADER& header)
    {
        if (IsEqualGUID(header.ProviderId, Microsoft_Windows_Dwm_Core::GUID)) compositors.insert(header.ProcessId);
        return IsEqualGUID(header.ProviderId, Microsoft_Windows_DXGI::GUID) && compositors.contains(header.ProcessId);
    }

    void collect()
    {
        if (!consumer.mReadyCount) return;
        consumer.DequeuePresentEvents(ready);
        for (const auto& present : ready)
            if (present) frames.push_back(convert(*present));
        ready.clear();
    }
};

FrameTracker::FrameTracker(int64_t qpcFrequency) : state_(std::make_unique<State>())
{
    auto& consumer = state_->consumer;
    consumer.mIsRealtimeSession = false;
    consumer.mTrackFrameType = true;
    consumer.mDeferralTimeLimit = uint64_t(2 * qpcFrequency);
    // Frames are collected on this same thread, so waiting for another one to drain the buffer would never end.
    consumer.mDisableOfflineBackpressure = true;
}

FrameTracker::~FrameTracker() = default;

bool FrameTracker::wants(const GUID& provider) { return handlerOf(provider) != nullptr; }

void FrameTracker::onEvent(EVENT_RECORD& record)
{
    Handler handler = handlerOf(record.EventHeader.ProviderId);
    if (!handler || state_->isStray(record.EventHeader)) return;
    // The library throws if the data of an event does not match its description. Ignore that event.
    try { handler(state_->consumer, record); }
    catch (const std::exception&) {}
    state_->collect();
}

std::vector<TrackedFrame> FrameTracker::finish()
{
    // Take the frames that were still waiting for later events.
    state_->consumer.mReadyCount = state_->consumer.mCompletedCount;
    state_->collect();
    auto frames = std::move(state_->frames);
    std::ranges::stable_sort(frames, {}, [](const TrackedFrame& f) { return f.frame.presentStart; });

    std::map<std::pair<uint32_t, uint64_t>, int64_t> lastEnd;
    for (TrackedFrame& tracked : frames)
    {
        GameFrame& frame = tracked.frame;
        // A generated frame does not interrupt the work of the game.
        if (isGenerated(frame.origin)) continue;
        int64_t& previous = lastEnd[{ frame.process, frame.swapChain }];
        if (previous <= frame.presentStart) frame.cpuStart = previous;
        previous = frame.presentEnd;
    }
    return frames;
}
}

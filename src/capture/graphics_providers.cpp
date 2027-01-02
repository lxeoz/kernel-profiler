#include "capture/graphics_providers.h"
#include "base/error.h"
#include "base/event_sources.h"
#include "base/text.h"

#include <evntprov.h>
#include <cstring>

namespace kprof
{
namespace
{
constexpr USHORT kDxgKrnlEvents[] = {
    166, 501, 168, 171, 172, 215, 184, 116, 259, 386, 252, 266, 17, 273, 382,   // present, flip, blit and vsync
    178, 244, 180,                          // queue packets
    175, 177, 450, 451,                     // DMA packets
    432,                                    // log that the GPU keeps when it schedules its own queues
    27, 28, 29, 30, 31, 32, 422, 423, 424,  // devices, contexts and hardware queues
    250,                                    // what each engine of the GPU is for
    110 };                                  // the two identifiers of each graphics card: that of the events and that of programs
constexpr USHORT kDxgKrnlState[] = { 29, 32, 424, 250, 110 };
constexpr USHORT kDxgKrnlObjects[] = { 27, 28, 29, 30, 31, 32, 422, 423, 424, 250, 110 };
// Never the input events: they say which key was pressed in any program. InputMeter listens to them, only in memory.
constexpr USHORT kWin32kEvents[] = { 201, 301,
    26 };                                   // another program is now in front
constexpr USHORT kDwmEvents[] = { 15, 196, 64, 69, 70, 101 };
constexpr USHORT kDxgiEvents[] = { 42, 43, 55, 56 };
constexpr USHORT kD3D9Events[] = { 1, 2 };
constexpr USHORT kNvidiaEvents[] = { 1 };
constexpr USHORT kFrameTypeEvents[] = { 1, 2 };
constexpr USHORT kGameMarkerEvents[] = { 0 };       // told apart by name: all of them have this id

// Keywords: Base and Present; Resource and LongHaul for the contexts; HardwareSchedulingLog.
constexpr ULONGLONG kDxgKrnlKeywords = 0x8000001 | 0x840 | 0x4000000;

// DxgKrnl goes first, so that its events are already being recorded when the first Present of a program
// arrives. The keyword of the DWM events is 0x1 in Windows 10 and 0x80 in Windows 11: both are requested.
constexpr EventProvider kProviders[] = {
    { L"DxgKrnl", source::DxgKrnl, TRACE_LEVEL_INFORMATION, kDxgKrnlKeywords, kDxgKrnlEvents },
    { L"Win32k", source::Win32k, TRACE_LEVEL_INFORMATION, 0x1000 | 0x20000, kWin32kEvents },
    { L"Dwm-Core", source::DwmCore, TRACE_LEVEL_VERBOSE, 0x81, kDwmEvents },
    { L"DXGI", source::Dxgi, TRACE_LEVEL_INFORMATION, 0x2, kDxgiEvents },
    { L"D3D9", source::D3D9, TRACE_LEVEL_INFORMATION, 0x2, kD3D9Events },
    { L"NVIDIA", source::NvidiaDisplay, TRACE_LEVEL_INFORMATION, 0x1000000000000000, kNvidiaEvents },
    { L"Frame types", source::FrameTypes, TRACE_LEVEL_INFORMATION, 0x1, kFrameTypeEvents },
    { L"Game markers", source::GameMarkers, TRACE_LEVEL_VERBOSE, 0x1, kGameMarkerEvents },
};

constexpr USHORT kVideoMemoryEvents[] = {
    366, 367, 370,                          // how much each process may use, how much it uses, and how much was moved out to system memory
    338, 339,                               // a program asks for memory to be ready in the graphics card, and it is
    297, 300 };                             // a thread waits for a fence, and the fence is reached: tells which waits were for that memory
constexpr ULONGLONG kVideoMemoryKeyword = 0x4;

// When each call that creates a pipeline starts and ends, and what the shader cache had for it. The keyword is that of slow calls:
// none of these events comes with each object that is drawn.
constexpr USHORT kPipelineEvents[] = {
    155, 156,                               // a graphics or compute pipeline
    157, 158, 159, 160,                     // a state object, used by ray tracing, and an addition to one
    161, 162, 163 };                        // the cache, for each of those three: only in the Direct3D 12 that newer games bring with them
constexpr EventProvider kPipelines{ L"Direct3D 12", source::Direct3D12, TRACE_LEVEL_INFORMATION, 0x400, kPipelineEvents };
}

ULONG controlProvider(TRACEHANDLE session, const EventProvider& provider, std::span<const USHORT> events, ULONG code, ULONG timeout)
{
    alignas(EVENT_FILTER_EVENT_ID) BYTE storage[sizeof(EVENT_FILTER_EVENT_ID) + MAX_EVENT_FILTER_EVENT_ID_COUNT * sizeof(USHORT)]{};
    if (events.empty() || events.size() > MAX_EVENT_FILTER_EVENT_ID_COUNT) return ERROR_INVALID_PARAMETER;
    auto* ids = reinterpret_cast<EVENT_FILTER_EVENT_ID*>(storage);
    ids->FilterIn = TRUE;
    ids->Count = (USHORT)events.size();
    memcpy(ids->Events, events.data(), events.size_bytes());

    EVENT_FILTER_DESCRIPTOR filter{};
    filter.Ptr = (ULONGLONG)ids;
    filter.Size = (ULONG)(FIELD_OFFSET(EVENT_FILTER_EVENT_ID, Events) + events.size_bytes());   // must be exact
    filter.Type = EVENT_FILTER_TYPE_EVENT_ID;

    ENABLE_TRACE_PARAMETERS parameters{};
    parameters.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
    parameters.EnableFilterDesc = &filter;
    parameters.FilterDescCount = 1;
    return EnableTraceEx2(session, &provider.id, code, provider.level, provider.keywords, 0, timeout, &parameters);
}

std::span<const EventProvider> graphicsProviders() { return kProviders; }

EventProvider graphicsObjectsProvider()
{
    EventProvider provider = kProviders[0];
    provider.events = kDxgKrnlObjects;
    return provider;
}

ULONG enableProvider(TRACEHANDLE session, const EventProvider& provider)
{
    return controlProvider(session, provider, provider.events, EVENT_CONTROL_CODE_ENABLE_PROVIDER);
}

void enableGraphicsProviders(TRACEHANDLE session, bool videoMemory, std::vector<std::string>& warnings)
{
    // A session enables each provider once: a second request for other events would replace the first.
    std::vector<USHORT> kernelEvents(std::begin(kDxgKrnlEvents), std::end(kDxgKrnlEvents));
    if (videoMemory) kernelEvents.append_range(kVideoMemoryEvents);
    for (EventProvider provider : kProviders)
    {
        if (provider.id == source::DxgKrnl)
        {
            provider.events = kernelEvents;
            if (videoMemory) provider.keywords |= kVideoMemoryKeyword;
        }
        if (ULONG s = enableProvider(session, provider); s != ERROR_SUCCESS)
            warnings.push_back("No graphics events from " + narrow(provider.name) + ": " + describeWin32(s));
    }
}

const EventProvider& pipelineProvider() { return kPipelines; }

bool enablePipelines(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    const ULONG s = enableProvider(session, kPipelines);
    if (s != ERROR_SUCCESS) warnings.push_back("Shaders that are compiled will only be known by the names of functions: " + describeWin32(s));
    return s == ERROR_SUCCESS;
}

void enableGraphicsState(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    if (ULONG s = controlProvider(session, kProviders[0], kDxgKrnlState, EVENT_CONTROL_CODE_ENABLE_PROVIDER); s != ERROR_SUCCESS)
        warnings.push_back("Missing the GPU contexts that already existed: " + describeWin32(s));
}

void captureGraphicsState(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    if (ULONG s = controlProvider(session, kProviders[0], kDxgKrnlState, EVENT_CONTROL_CODE_CAPTURE_STATE); s != ERROR_SUCCESS)
        warnings.push_back("Missing the GPU contexts that already existed: " + describeWin32(s));
}
}

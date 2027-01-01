#pragma once
#include <windows.h>
#include <evntrace.h>
#include <span>
#include <string>
#include <vector>

namespace kprof
{
struct EventProvider
{
    const wchar_t* name;
    GUID id;
    UCHAR level;
    ULONGLONG keywords;
    std::span<const USHORT> events;     // only these reach the session
};

// Those needed to follow each frame to the screen and the work of the GPU.
std::span<const EventProvider> graphicsProviders();

// Applies `code` (enable, disable, capture state) for `events` only. With a timeout, in ms, it waits until every program has been told.
ULONG controlProvider(TRACEHANDLE session, const EventProvider& provider, std::span<const USHORT> events, ULONG code, ULONG timeout = 0);

ULONG enableProvider(TRACEHANDLE session, const EventProvider& provider);     // with all of provider.events

// Adds to `warnings` those that could not be enabled; recording goes on without them.
// videoMemory: also record how much video memory each process uses, and what waits until some is ready.
void enableGraphicsProviders(TRACEHANDLE session, bool videoMemory, std::vector<std::string>& warnings);
// When each program creates Direct3D 12 pipelines, which is when shaders are compiled. Nothing from before the recording is needed
// to understand these events, so a snapshot adds nothing for them.
const EventProvider& pipelineProvider();
bool enablePipelines(TRACEHANDLE session, std::vector<std::string>& warnings);
// What programs open and close in the graphics cards, without the work that they do.
EventProvider graphicsObjectsProvider();
// Only the events of captureGraphicsState(), for a session that does not follow frames.
void enableGraphicsState(TRACEHANDLE session, std::vector<std::string>& warnings);

// Asks DxgKrnl to list the devices, contexts and queues that already exist: without them, the GPU
// packets of programs that were already running would have no owner.
void captureGraphicsState(TRACEHANDLE session, std::vector<std::string>& warnings);
}

#include "capture/system_providers.h"
#include "base/error.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "capture/graphics_providers.h"

namespace kprof
{
namespace
{
constexpr USHORT kMemoryEvents[] = { 1 };                       // page lists, twice a second
constexpr USHORT kProcessorEvents[] = { 12,                     // the real speed of each CPU
    14, 15,                                                     // a core is parked or unparked
    47, 48,                                                     // limits set by the firmware or the temperature
    64 };                                                       // state of each processor, on request
constexpr USHORT kProcessorState[] = { 64 };
// What the Windows mixer did, never what was playing. Its other events about glitches also come when nothing was heard.
constexpr USHORT kAudioEvents[] = { 33,                         // a stream had no data when it was asked for it
    44,                                                         // the device had already played everything that was mixed
    160 };                                                      // a stream was served, and whose it is

constexpr EventProvider kMemory{ L"Kernel-Memory", source::KernelMemory, TRACE_LEVEL_INFORMATION, 0x20, kMemoryEvents };
constexpr EventProvider kAudio{ L"Audio", source::Audio, TRACE_LEVEL_VERBOSE, 0x0600000000000000, kAudioEvents };
constexpr EventProvider kProcessor{ L"Kernel-Processor-Power", source::ProcessorPower, TRACE_LEVEL_VERBOSE, 0x2, kProcessorEvents };

void request(TRACEHANDLE session, const EventProvider& provider, std::span<const USHORT> events, ULONG code, std::vector<std::string>& warnings)
{
    if (ULONG s = controlProvider(session, provider, events, code); s != ERROR_SUCCESS)
        warnings.push_back("No events from " + narrow(provider.name) + ": " + describeWin32(s));
}
}

void enableSystemProviders(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    request(session, kMemory, kMemoryEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
    request(session, kProcessor, kProcessorEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
}

bool enableAudioProvider(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    const size_t before = warnings.size();
    request(session, kAudio, kAudioEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
    return warnings.size() == before;
}

void enableProcessorState(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    request(session, kProcessor, kProcessorState, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
}

void captureProcessorState(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    request(session, kProcessor, kProcessorState, EVENT_CONTROL_CODE_CAPTURE_STATE, warnings);
}
}

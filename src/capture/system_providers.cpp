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
// Only when a program or Windows sets it. Never event 8, for each short boost that Windows gives: there can be thousands per second.
constexpr USHORT kPriorityEvents[] = { 7 };
constexpr USHORT kMultimediaEvents[] = { 7, 8 };                // a thread joins it, and leaves it

constexpr EventProvider kMemory{ L"Kernel-Memory", source::KernelMemory, TRACE_LEVEL_INFORMATION, 0x20, kMemoryEvents };
constexpr EventProvider kAudio{ L"Audio", source::Audio, TRACE_LEVEL_VERBOSE, 0x0600000000000000, kAudioEvents };
constexpr EventProvider kPriorities{ L"Kernel-Process", source::KernelProcess, TRACE_LEVEL_INFORMATION, 0x80, kPriorityEvents };
constexpr EventProvider kMultimedia{ L"MMCSS", source::Multimedia, TRACE_LEVEL_INFORMATION, 0, kMultimediaEvents };     // its events have no keyword
constexpr EventProvider kProcessor{ L"Kernel-Processor-Power", source::ProcessorPower, TRACE_LEVEL_VERBOSE, 0x2, kProcessorEvents };

bool request(TRACEHANDLE session, const EventProvider& provider, std::span<const USHORT> events, ULONG code, std::vector<std::string>& warnings)
{
    const ULONG s = controlProvider(session, provider, events, code);
    if (s != ERROR_SUCCESS) warnings.push_back("No events from " + narrow(provider.name) + ": " + describeWin32(s));
    return s == ERROR_SUCCESS;
}
}

void enableSystemProviders(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    request(session, kMemory, kMemoryEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
    request(session, kProcessor, kProcessorEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
}

bool enableAudioProvider(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    return request(session, kAudio, kAudioEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
}

bool enablePriorityChanges(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    return request(session, kPriorities, kPriorityEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
}

bool enableMultimediaThreads(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    return request(session, kMultimedia, kMultimediaEvents, EVENT_CONTROL_CODE_ENABLE_PROVIDER, warnings);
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

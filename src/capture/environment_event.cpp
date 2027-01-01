#include "capture/environment_event.h"
#include "base/event_sources.h"
#include "capture/screens.h"
#include "capture/session_properties.h"

#include <evntprov.h>

namespace kprof
{
namespace
{
// An event of its own for the windows: a reader that does not know it skips it.
constexpr EVENT_DESCRIPTOR kEnvironmentEvent = { 1, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };
constexpr EVENT_DESCRIPTOR kWindowsEvent = { 2, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };

struct Registration
{
    REGHANDLE handle = 0;
    ULONG status = EventRegister(&source::OwnEnvironment, nullptr, nullptr, &handle);
    Registration() = default;
    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;
    ~Registration() { if (status == ERROR_SUCCESS) EventUnregister(handle); }
};

ULONG write(TRACEHANDLE session, const EVENT_DESCRIPTOR& event, const std::string& text)
{
    Registration provider;
    if (provider.status != ERROR_SUCCESS) return provider.status;
    if (ULONG s = enableOwnProvider(session, source::OwnEnvironment, event.Keyword); s != ERROR_SUCCESS) return s;
    if (!EventEnabled(provider.handle, &event)) return ERROR_NOT_READY;

    EVENT_DATA_DESCRIPTOR data;
    EventDataDescCreate(&data, text.data(), (ULONG)text.size());
    return EventWrite(provider.handle, &event, 1, &data);
}
}

ULONG writeEnvironment(TRACEHANDLE session, const Environment& environment) { return write(session, kEnvironmentEvent, serializeEnvironment(environment)); }

ULONG writeWindows(TRACEHANDLE session)
{
    const std::string windows = serializeWindows(queryWindows());
    return windows.empty() ? ERROR_SUCCESS : write(session, kWindowsEvent, windows);
}
}

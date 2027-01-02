#include "capture/environment_event.h"
#include "base/event_sources.h"
#include "capture/screens.h"
#include "capture/session_properties.h"

#include <evntprov.h>

namespace kprof
{
namespace
{
// Events of their own for the windows and the services: a reader that does not know them skips them.
constexpr EVENT_DESCRIPTOR kEnvironmentEvent = { 1, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };
constexpr EVENT_DESCRIPTOR kWindowsEvent = { 2, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };
constexpr EVENT_DESCRIPTOR kServicesEvent = { 3, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };
constexpr size_t kMostServices = 30'000;        // bytes in each event, which cannot have more than 64 KB

struct Registration
{
    REGHANDLE handle = 0;
    ULONG status = EventRegister(&source::OwnEnvironment, nullptr, nullptr, &handle);
    Registration() = default;
    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;
    ~Registration() { if (status == ERROR_SUCCESS) EventUnregister(handle); }
};

ULONG write(TRACEHANDLE session, const EVENT_DESCRIPTOR& event, std::string_view text)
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

ULONG writeServices(TRACEHANDLE session, std::string_view services)
{
    while (!services.empty())
    {
        // Whole lines: each event is read on its own.
        const size_t cut = services.size() <= kMostServices ? services.size() : services.rfind('\n', kMostServices - 1) + 1;
        if (!cut) return ERROR_INVALID_DATA;
        if (ULONG s = write(session, kServicesEvent, services.substr(0, cut)); s != ERROR_SUCCESS) return s;
        services.remove_prefix(cut);
    }
    return ERROR_SUCCESS;
}
}

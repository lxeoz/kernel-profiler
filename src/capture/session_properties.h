#pragma once
#include <windows.h>
#include <evntrace.h>
#include <string>
#include <vector>

namespace kprof
{
// EVENT_TRACE_PROPERTIES followed by the session name and the file path, with the QPC clock.
class SessionProperties
{
public:
    // file: where to record. Commands on an open session write its path here instead.
    explicit SessionProperties(const std::wstring& file = {});
    EVENT_TRACE_PROPERTIES* get() { return reinterpret_cast<EVENT_TRACE_PROPERTIES*>(storage_.data()); }
    EVENT_TRACE_PROPERTIES* operator->() { return get(); }
    std::wstring file() const;          // where it records; empty if it does so in memory

private:
    std::vector<BYTE> storage_;
};

// Sends a command (stop, flush...) to an open session. Leaves its counters in `properties`.
ULONG controlSession(TRACEHANDLE session, SessionProperties& properties, ULONG command);
void stopSessionNamed(const wchar_t* name);
ULONG stopSessionNamed(const wchar_t* name, SessionProperties& properties);      // `properties` ends with its last state
// Works without permission to control the session.
bool sessionExists(const wchar_t* name);
// Makes `session` record the events that this process writes with a provider of its own. It returns once the provider has been
// told, so that not even the first event is lost.
ULONG enableOwnProvider(TRACEHANDLE session, const GUID& provider, ULONGLONG keyword);
}

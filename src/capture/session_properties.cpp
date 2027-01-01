#include "capture/session_properties.h"

#include <algorithm>
#include <cstring>

namespace kprof
{
namespace
{
constexpr size_t kNameBytes = 256;
constexpr size_t kPathBytes = 32768;
constexpr ULONG kQpcClock = 1;
constexpr ULONG kEnableTimeoutMs = 2000;
}

SessionProperties::SessionProperties(const std::wstring& file)
{
    // On stop, ETW writes the full path here, so room is always reserved.
    size_t fileBytes = std::max((file.size() + 1) * sizeof(wchar_t), kPathBytes);
    storage_.resize(sizeof(EVENT_TRACE_PROPERTIES) + kNameBytes + fileBytes);
    auto* p = get();
    p->Wnode.BufferSize = (ULONG)storage_.size();
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = kQpcClock;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    p->LogFileNameOffset = (ULONG)(sizeof(EVENT_TRACE_PROPERTIES) + kNameBytes);
    memcpy(storage_.data() + p->LogFileNameOffset, file.c_str(), (file.size() + 1) * sizeof(wchar_t));
}

std::wstring SessionProperties::file() const
{
    const auto* p = reinterpret_cast<const EVENT_TRACE_PROPERTIES*>(storage_.data());
    // A session in memory has here the file of its last snapshot.
    if ((p->LogFileMode & (EVENT_TRACE_BUFFERING_MODE | EVENT_TRACE_REAL_TIME_MODE)) || !p->LogFileNameOffset || p->LogFileNameOffset >= storage_.size()) return {};
    const auto* text = reinterpret_cast<const wchar_t*>(storage_.data() + p->LogFileNameOffset);
    return std::wstring(text, wcsnlen(text, (storage_.size() - p->LogFileNameOffset) / sizeof(wchar_t)));
}

ULONG controlSession(TRACEHANDLE session, SessionProperties& properties, ULONG command)
{
    ULONG status = ControlTraceW(session, nullptr, properties.get(), command);
    return status == ERROR_MORE_DATA ? ERROR_SUCCESS : status;  // done: only a name did not fit
}

void stopSessionNamed(const wchar_t* name)
{
    SessionProperties properties;
    stopSessionNamed(name, properties);
}

ULONG stopSessionNamed(const wchar_t* name, SessionProperties& properties)
{
    const ULONG status = ControlTraceW(0, name, properties.get(), EVENT_TRACE_CONTROL_STOP);
    return status == ERROR_MORE_DATA ? ERROR_SUCCESS : status;
}

bool sessionExists(const wchar_t* name)
{
    SessionProperties properties;
    const ULONG status = ControlTraceW(0, name, properties.get(), EVENT_TRACE_CONTROL_QUERY);
    // Windows looks for the session before checking permissions: access is only denied to one that exists.
    return status == ERROR_SUCCESS || status == ERROR_MORE_DATA || status == ERROR_ACCESS_DENIED;
}

ULONG enableOwnProvider(TRACEHANDLE session, const GUID& provider, ULONGLONG keyword)
{
    ENABLE_TRACE_PARAMETERS parameters{};
    parameters.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
    return EnableTraceEx2(session, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, keyword, 0, kEnableTimeoutMs, &parameters);
}
}

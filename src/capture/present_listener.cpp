#include "capture/present_listener.h"
#include "base/event_sources.h"
#include "capture/graphics_providers.h"
#include "capture/session_names.h"
#include "capture/session_properties.h"

#include <algorithm>
#include <cstring>

namespace kprof
{
namespace
{
constexpr USHORT kDxgiPresents[] = { 42, 55 }, kD3D9Presents[] = { 1 }, kKernelPresents[] = { 184 };
constexpr uint32_t kTestOnly = 1;           // DXGI_PRESENT_TEST: only asks whether the window is visible

constexpr EventProvider kProviders[] = {
    { L"DXGI", source::Dxgi, TRACE_LEVEL_INFORMATION, 0x2, kDxgiPresents },
    { L"D3D9", source::D3D9, TRACE_LEVEL_INFORMATION, 0x2, kD3D9Presents },
    { L"DxgKrnl", source::DxgKrnl, TRACE_LEVEL_INFORMATION, 0x8000000, kKernelPresents } };

constexpr ULONG kBufferKb = 32, kFlushSeconds = 1;
constexpr size_t kMaxQueued = 1 << 18;      // with more, nobody is taking them and the oldest are useless

ULONG openSession(TRACEHANDLE& session)
{
    SessionProperties properties;
    properties->LogFileNameOffset = 0;
    properties->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    properties->BufferSize = kBufferKb;
    properties->FlushTimer = kFlushSeconds;
    return StartTraceW(&session, kLiveSessionName, properties.get());
}
}

std::optional<LivePresent> decodePresent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    LivePresent present{ .process = header.ProcessId, .time = header.TimeStamp.QuadPart };
    const USHORT id = header.EventDescriptor.Id;
    if (header.ProviderId == source::DxgKrnl) return id == kKernelPresents[0] ? std::optional(present) : std::nullopt;

    const bool dxgi = header.ProviderId == source::Dxgi && std::ranges::contains(kDxgiPresents, id);
    if (!dxgi && !(header.ProviderId == source::D3D9 && id == kD3D9Presents[0])) return std::nullopt;
    // Both start with the address of the swap chain, 32 or 64 bits wide like the program, and the flags.
    const size_t pointer = header.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER ? 4 : 8;
    uint32_t flags = 0;
    if (!record.UserData || record.UserDataLength < pointer + sizeof(flags)) return std::nullopt;
    const auto* data = static_cast<const BYTE*>(record.UserData);
    memcpy(&present.surface, data, pointer);
    memcpy(&flags, data + pointer, sizeof(flags));
    if (dxgi && (flags & kTestOnly)) return std::nullopt;
    present.runtime = true;
    return present;
}

Result<std::unique_ptr<PresentListener>> PresentListener::start()
{
    std::unique_ptr<PresentListener> listener(new PresentListener);
    listener->arrived_ = UniqueHandle(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!listener->arrived_) return fail("Could not follow the frames live: " + describeWin32(GetLastError()));
    ULONG status = openSession(listener->session_);
    if (status == ERROR_ALREADY_EXISTS)
    {
        stopSessionNamed(kLiveSessionName);
        status = openSession(listener->session_);
    }
    if (status != ERROR_SUCCESS) return fail("Could not follow the frames live: " + describeWin32(status));
    bool any = false;
    for (const EventProvider& provider : kProviders) any |= enableProvider(listener->session_, provider) == ERROR_SUCCESS;
    if (!any) return fail("Could not follow the frames live.");

    EVENT_TRACE_LOGFILEW log{};
    std::wstring name = kLiveSessionName;
    log.LoggerName = name.data();
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    log.EventRecordCallback = onEvent;
    log.BufferCallback = onBuffer;
    log.Context = listener.get();
    listener->reader_ = OpenTraceW(&log);
    if (listener->reader_ == INVALID_PROCESSTRACE_HANDLE) return fail("Could not follow the frames live: " + describeWin32(GetLastError()));
    listener->thread_ = std::jthread([self = listener.get()] { ProcessTrace(&self->reader_, 1, nullptr, nullptr); });
    return listener;
}

PresentListener::~PresentListener()
{
    // Without the session, ProcessTrace has nothing left to wait for.
    SessionProperties counters;
    if (session_) controlSession(session_, counters, EVENT_TRACE_CONTROL_STOP);
    if (reader_ != INVALID_PROCESSTRACE_HANDLE) CloseTrace(reader_);
}

void WINAPI PresentListener::onEvent(EVENT_RECORD* record)
{
    auto& self = *static_cast<PresentListener*>(record->UserContext);
    // An exception (out of memory) cannot cross ProcessTrace, and losing one frame does not matter.
    try { if (auto present = decodePresent(*record)) self.batch_.push_back(*present); }
    catch (const std::exception&) {}
}

ULONG WINAPI PresentListener::onBuffer(EVENT_TRACE_LOGFILEW* log)
{
    auto& self = *static_cast<PresentListener*>(log->Context);
    if (self.batch_.empty()) return TRUE;
    try
    {
        std::scoped_lock lock(self.mutex_);
        if (self.ready_.size() + self.batch_.size() > kMaxQueued) self.ready_.clear(), self.dropped_ = true;
        self.ready_.insert(self.ready_.end(), self.batch_.begin(), self.batch_.end());
    }
    catch (const std::exception&) {}
    self.batch_.clear();
    SetEvent(self.arrived_.get());
    return TRUE;
}

bool PresentListener::flush()
{
    SessionProperties counters;
    return controlSession(session_, counters, EVENT_TRACE_CONTROL_FLUSH) == ERROR_SUCCESS;
}

bool PresentListener::missedAny()
{
    SessionProperties counters;
    if (controlSession(session_, counters, EVENT_TRACE_CONTROL_QUERY) != ERROR_SUCCESS || counters->EventsLost || counters->RealTimeBuffersLost) return true;
    std::scoped_lock lock(mutex_);
    return dropped_;
}

std::vector<LivePresent> PresentListener::take()
{
    std::scoped_lock lock(mutex_);
    return std::exchange(ready_, {});
}
}

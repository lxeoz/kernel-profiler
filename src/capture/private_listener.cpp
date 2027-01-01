#include "capture/private_listener.h"
#include "base/clock.h"
#include "capture/session_properties.h"

#include <evntprov.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace kprof
{
namespace
{
// Keywords of the events of this program: batches go to the recording, and marks to the helper session.
constexpr ULONGLONG kWritten = 1, kMarks = 2;
constexpr EVENT_DESCRIPTOR kBatchEvent = { 1, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, kWritten };
constexpr EVENT_DESCRIPTOR kMarkEvent = { 2, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, kMarks };

// Room for some 40,000 events, in case this program has to wait for a CPU. If the program is killed, Windows keeps
// no more than that.
constexpr ULONG kBufferKb = 64, kMaxBuffers = 64, kFlushSeconds = 1;
constexpr std::chrono::milliseconds kBetweenFlushes{ 50 }, kPatience{ 3000 };
}

PrivateListener::PrivateListener(const wchar_t* session, const GUID& own) : name_(session), own_(own) {}
PrivateListener::~PrivateListener() = default;

ULONG PrivateListener::openSession()
{
    SessionProperties properties;
    properties->LogFileNameOffset = 0;
    properties->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    properties->BufferSize = kBufferKb;
    properties->MaximumBuffers = kMaxBuffers;
    properties->FlushTimer = kFlushSeconds;
    return StartTraceW(&session_, name_, properties.get());
}

Result<void> PrivateListener::open(TRACEHANDLE recording, const EventProvider& source)
{
    auto failed = [](ULONG status) { return fail(describeWin32(status)); };
    source_ = source.id;
    if (ULONG s = EventRegister(&own_, nullptr, nullptr, &writer_); s != ERROR_SUCCESS) return failed(s);
    ULONG status = openSession();
    if (status == ERROR_ALREADY_EXISTS)
    {
        stopSessionNamed(name_);
        status = openSession();
    }
    if (status != ERROR_SUCCESS) return failed(status);
    for (auto [session, keyword] : { std::pair(recording, kWritten), std::pair(session_, kMarks) })
        if (ULONG s = session ? enableOwnProvider(session, own_, keyword) : ERROR_SUCCESS; s != ERROR_SUCCESS) return failed(s);

    // The reader has to be there before the first event arrives, or Windows starts to store them in a file.
    EVENT_TRACE_LOGFILEW log{};
    std::wstring name = name_;
    log.LoggerName = name.data();
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    log.EventRecordCallback = onEvent;
    log.BufferCallback = onBuffer;
    log.Context = this;
    reader_ = OpenTraceW(&log);
    if (reader_ == INVALID_PROCESSTRACE_HANDLE) return failed(GetLastError());

    // Even if nothing is ever heard, the capture has to say that this was listening.
    written_ = currentTicks();
    write(written_);
    thread_ = std::jthread([this] { ProcessTrace(&reader_, 1, nullptr, nullptr); });
    if (ULONG s = enableProvider(session_, source); s != ERROR_SUCCESS) return failed(s);
    return {};
}

Result<void> PrivateListener::writeInto(TRACEHANDLE session) const
{
    if (ULONG s = enableOwnProvider(session, own_, kWritten); s != ERROR_SUCCESS) return fail(describeWin32(s));
    return {};
}

Result<void> PrivateListener::askForState(const EventProvider& source) const
{
    if (ULONG s = controlProvider(session_, source, source.events, EVENT_CONTROL_CODE_CAPTURE_STATE); s != ERROR_SUCCESS) return fail(describeWin32(s));
    return {};
}

void PrivateListener::close()
{
    // Stopping the session delivers what it still holds, and then ProcessTrace returns.
    const int64_t until = currentTicks();
    SessionProperties counters;
    if (session_) controlSession(session_, counters, EVENT_TRACE_CONTROL_STOP);
    if (thread_.joinable())
    {
        thread_.join();
        lost_.told(counters->EventsLost + counters->RealTimeBuffersLost);
        write(until);
    }
    session_ = 0;
    if (reader_ != INVALID_PROCESSTRACE_HANDLE) CloseTrace(std::exchange(reader_, INVALID_PROCESSTRACE_HANDLE));
    if (writer_) EventUnregister(std::exchange(writer_, 0));
}

bool PrivateListener::catchUp()
{
    const uint32_t mark = ++marksAsked_;
    EVENT_DATA_DESCRIPTOR data;
    EventDataDescCreate(&data, &mark, sizeof(mark));
    if (EventWrite(writer_, &kMarkEvent, 1, &data) != ERROR_SUCCESS) return false;
    // To deliver events in order, Windows holds back the last ones until it sees what comes after: one flush is not enough.
    for (const auto end = std::chrono::steady_clock::now() + kPatience; std::chrono::steady_clock::now() < end;)
    {
        SessionProperties counters;
        if (controlSession(session_, counters, EVENT_TRACE_CONTROL_FLUSH) == ERROR_SUCCESS) lost_.told(counters->EventsLost + counters->RealTimeBuffersLost);
        std::unique_lock lock(mutex_);
        if (marked_.wait_for(lock, kBetweenFlushes, [&] { return marksSeen_ >= mark; })) return true;
    }
    return false;
}

bool PrivateListener::send(std::span<EVENT_DATA_DESCRIPTOR> data) { return EventWrite(writer_, &kBatchEvent, (ULONG)data.size(), data.data()) == ERROR_SUCCESS; }

void WINAPI PrivateListener::onEvent(EVENT_RECORD* record)
{
    auto& self = *static_cast<PrivateListener*>(record->UserContext);
    const EVENT_HEADER& header = record->EventHeader;
    if (header.ProviderId == self.own_ && header.EventDescriptor.Id == kMarkEvent.Id && record->UserDataLength >= sizeof(uint32_t))
    {
        self.write(header.TimeStamp.QuadPart);
        std::scoped_lock lock(self.mutex_);
        memcpy(&self.marksSeen_, record->UserData, sizeof(self.marksSeen_));
        self.marked_.notify_all();
        return;
    }
    if (header.ProviderId != self.source_) return;
    self.latest_ = std::max(self.latest_, header.TimeStamp.QuadPart);
    // An exception (out of memory) cannot cross ProcessTrace.
    try { self.hear(*record); }
    catch (const std::exception&) { self.lost_.addOwn(); }
}

ULONG WINAPI PrivateListener::onBuffer(EVENT_TRACE_LOGFILEW* log)
{
    auto& self = *static_cast<PrivateListener*>(log->Context);
    // Buffers come in bursts, one per CPU: a few batches per second are enough.
    if (static const int64_t kEvery = ticksPerSecond() / 4; self.latest_ - self.written_ < kEvery) return TRUE;
    SessionProperties counters;
    if (controlSession(self.session_, counters, EVENT_TRACE_CONTROL_QUERY) == ERROR_SUCCESS) self.lost_.told(counters->EventsLost + counters->RealTimeBuffersLost);
    self.write(self.latest_);
    return TRUE;
}
}

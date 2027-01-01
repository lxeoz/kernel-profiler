#include "trace/etl_reader.h"
#include "base/etl_format.h"

#include <algorithm>
#include <exception>

namespace kprof
{
namespace
{
constexpr uint32_t kMaxCpus = 2048;     // Windows limit; a damaged trace may claim more
// An event is misplaced if it comes this long after a later one.
constexpr double kOrderTolerance = 0.1; // seconds
constexpr uint32_t kMaxMisplaced = 100;
// The header says when the file ends by the system clock, which may have been adjusted while recording.
constexpr double kEndTolerance = 3600;  // seconds

struct Pass
{
    const std::function<void(EVENT_RECORD&)>& handler;
    const std::function<void(double)>& progress;
    const std::stop_token& stop;
    uint32_t buffers = 0;               // how many the file claims to have
    int64_t tolerance = 0, latest = 0;  // ticks
    uint32_t misplaced = 0;             // events that came long after later ones
    int64_t length = 0, last = 0;       // longest possible duration and time; 0 = unknown
    uint32_t impossible = 0;            // events later than `last`, which are skipped
    std::string failure;
    bool handling = false;              // running code of this program, not of Windows

    bool stopped() const { return !failure.empty() || stop.stop_requested(); }

    // An exception (out of memory) cannot cross ProcessTrace: it is recorded and reading stops.
    template <class Call> void guard(Call call)
    {
        handling = true;
        try { call(); }
        catch (const std::exception& e) { failure = *e.what() ? e.what() : "internal error"; }
        handling = false;
    }
};

void WINAPI onRecord(EVENT_RECORD* record)
{
    // Windows only stops reading at the end of a buffer: until then, events are ignored.
    auto* pass = static_cast<Pass*>(record->UserContext);
    if (pass->stopped()) return;
    const int64_t time = record->EventHeader.TimeStamp.QuadPart;
    if (pass->length && !pass->last) pass->last = time < INT64_MAX - pass->length ? time + pass->length : INT64_MAX;
    if (pass->last && time > pass->last)
    {
        ++pass->impossible;
        return;
    }
    pass->latest = std::max(pass->latest, time);
    pass->misplaced += time < pass->latest - pass->tolerance;
    pass->guard([&] { pass->handler(*record); });
}

ULONG WINAPI onBuffer(EVENT_TRACE_LOGFILEW* log)
{
    auto* pass = static_cast<Pass*>(log->Context);
    if (pass->progress && pass->buffers && !pass->stopped())
        pass->guard([&] { pass->progress(std::min(1.0, (double)log->BuffersRead / pass->buffers)); });
    return !pass->stopped();
}

// A damaged file can make the code of Windows that decodes it crash. That is handled as a damaged trace,
// while a crash in the code of this program is left alone.
int inWindows(const Pass& pass, DWORD code)
{
    return !pass.handling && (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR || code == EXCEPTION_INT_DIVIDE_BY_ZERO)
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

TRACEHANDLE open(EVENT_TRACE_LOGFILEW& log, const Pass& pass, bool& crashed)
{
    __try { return OpenTraceW(&log); }
    __except (inWindows(pass, GetExceptionCode())) { crashed = true; }
    return INVALID_PROCESSTRACE_HANDLE;
}

ULONG process(TRACEHANDLE handle, const Pass& pass, bool& crashed)
{
    __try { return ProcessTrace(&handle, 1, nullptr, nullptr); }
    __except (inWindows(pass, GetExceptionCode())) { crashed = true; }
    return ERROR_FILE_CORRUPT;
}
}

FileEnd fileEnd(const TRACE_LOGFILE_HEADER& header, uint64_t size)
{
    if (header.EndTime.QuadPart <= 0) return FileEnd::NeverClosed;
    constexpr ULONG kShorter = EVENT_TRACE_COMPRESSED_MODE | etl::kRewritten;    // the count of buffers is not that of the file
    const bool wholeBuffers = (header.LogFileMode & EVENT_TRACE_FILE_MODE_SEQUENTIAL) && !(header.LogFileMode & kShorter);
    return wholeBuffers && size < (uint64_t)header.BuffersWritten * header.BufferSize ? FileEnd::CutShort : FileEnd::Complete;
}

std::unexpected<Error> loadCancelled() { return fail("Loading was canceled."); }

Result<TRACE_LOGFILE_HEADER> readEtl(const std::filesystem::path& file, const std::function<void(EVENT_RECORD&)>& handler,
    const std::function<void(double)>& progress, const std::stop_token& stop)
{
    Pass pass{ handler, progress, stop };
    std::wstring name = file.wstring();
    EVENT_TRACE_LOGFILEW log{};
    log.LogFileName = name.data();
    log.ProcessTraceMode = PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    log.EventRecordCallback = onRecord;
    log.BufferCallback = onBuffer;
    log.Context = &pass;

    bool crashed = false;
    TRACEHANDLE handle = open(log, pass, crashed);
    if (crashed) return fail("The trace is damaged and Windows cannot read it.");
    if (handle == INVALID_PROCESSTRACE_HANDLE) return fail("Could not open the trace: " + describeWin32(GetLastError()));

    constexpr ULONG kQpcClock = 1;
    TRACE_LOGFILE_HEADER header = log.LogfileHeader;
    bool supported = header.PointerSize == 8 && header.ReservedFlags == kQpcClock && header.PerfFreq.QuadPart > 0
        && header.NumberOfProcessors > 0 && header.NumberOfProcessors <= kMaxCpus;
    pass.buffers = header.BuffersWritten;
    pass.tolerance = (int64_t)(kOrderTolerance * (double)header.PerfFreq.QuadPart);
    // There is no end time if the PC was turned off while recording.
    if (header.EndTime.QuadPart > 0)
    {
        const double seconds = (double)(header.EndTime.QuadPart - header.StartTime.QuadPart) / 1e7;
        const double length = (std::max(seconds, 0.0) + kEndTolerance) * (double)header.PerfFreq.QuadPart;
        if (length < (double)(INT64_MAX / 4)) pass.length = (int64_t)length;
    }
    ULONG status = supported && !stop.stop_requested() ? process(handle, pass, crashed) : ERROR_NOT_SUPPORTED;
    // After a crash the trace is not closed: Windows may still hold its locks.
    if (crashed) return fail("The trace is damaged and Windows cannot read it.");
    CloseTrace(handle);

    if (!supported) return fail("Only Windows x64 traces with a QPC clock are supported.");
    if (stop.stop_requested()) return loadCancelled();
    if (!pass.failure.empty()) return fail("Could not process the trace: " + pass.failure);
    if (status != ERROR_SUCCESS) return fail("Could not read the trace: " + describeWin32(status));
    // A snapshot whose header does not say that it is one is read in file order, not by time. All the
    // results come from consecutive events, so they would be wrong without any sign of it.
    if (pass.misplaced > kMaxMisplaced) return fail("The events of the trace are out of order. If it is a snapshot, it was not saved correctly.");
    header.EventsLost += pass.impossible;   // they were in the file, but it is not known when they happened
    return header;
}
}

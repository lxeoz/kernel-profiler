#include "capture/capture_session.h"
#include "capture/kernel_session.h"
#include "capture/managed_code.h"
#include "capture/recording_limit.h"

namespace kprof
{
struct CaptureSession::State
{
    KernelSession kernel;
    std::filesystem::path file, folder;
    ULONG bufferKb = 0;
    CaptureProfile profile = CaptureProfile::Diagnose;
    RecordingLimit limit;
};

CaptureSession::CaptureSession(std::unique_ptr<State> state) : state_(std::move(state)) {}
CaptureSession::CaptureSession(CaptureSession&&) noexcept = default;
CaptureSession& CaptureSession::operator=(CaptureSession&&) noexcept = default;
CaptureSession::~CaptureSession() = default;

const std::vector<std::string>& CaptureSession::warnings() const { return state_->kernel.warnings(); }
bool CaptureSession::mark() { return state_->kernel.mark(); }

Result<CaptureSession> CaptureSession::start(const CaptureOptions& options)
{
    auto state = std::make_unique<State>();
    std::error_code error;
    const std::filesystem::path file = std::filesystem::absolute(options.output, error);
    if (error) return fail("The output path is not valid.");
    state->file = file;
    state->folder = file.parent_path();
    state->profile = options.profile;
    const auto space = std::filesystem::space(state->folder, error);
    if (error) return fail("Could not open the output folder: " + describeWin32((unsigned long)error.value()));
    auto limit = recordingLimit(space.available, space.capacity, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS), options.duration,
        options.maxBytes);
    if (!limit) return fail("There is not enough free disk space to record.");
    state->limit = *limit;

    KernelSession::Options session;
    session.profile = options.profile;
    session.sampleHz = options.sampleHz;
    session.counters = options.counters;
    session.extras = options.extras;
    session.file = file.wstring();
    session.maxFileMb = (ULONG)(limit->hard >> 20);
    state->bufferKb = session.bufferKb;
    if (auto started = state->kernel.start(session); !started) return std::unexpected(started.error());
    return CaptureSession(std::move(state));
}

CaptureProgress CaptureSession::progress()
{
    CaptureProgress now;
    SessionProperties session;
    const ULONG status = controlSession(state_->kernel.handle(), session, EVENT_TRACE_CONTROL_QUERY);
    if (status == ERROR_WMI_INSTANCE_NOT_FOUND) return { .full = true };
    if (status == ERROR_SUCCESS)
    {
        now.bytes = (uint64_t)session->BuffersWritten * session->BufferSize * 1024;
        now.eventsLost = session->EventsLost;
    }
    // Other programs write to the disk too.
    std::error_code error;
    const auto space = std::filesystem::space(state_->folder, error);
    now.full = now.bytes >= state_->limit.soft || (!error && space.available < state_->limit.reserve);
    return now;
}

Result<CaptureSummary> CaptureSession::stop()
{
    SessionProperties counters;
    const ULONG status = state_->kernel.stop(counters);
    if (status == ERROR_WMI_INSTANCE_NOT_FOUND) return CaptureSummary{ .cut = true };
    // ERROR_LOG_FILE_FULL: it stopped, but the last buffers did not fit. What is in the file is good.
    if (status != ERROR_SUCCESS && status != ERROR_LOG_FILE_FULL)
        return fail("Could not stop the capture: " + describeWin32(status));
    CaptureSummary summary{ counters->BuffersWritten, counters->EventsLost, counters->LogBuffersLost, status == ERROR_LOG_FILE_FULL, {} };
    if (!summary.cut && state_->profile == CaptureProfile::Diagnose) appendManagedCode(state_->file, state_->bufferKb, state_->limit.hard, summary.warnings);
    return summary;
}
}

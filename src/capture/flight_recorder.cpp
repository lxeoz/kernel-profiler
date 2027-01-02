#include "capture/flight_recorder.h"
#include "capture/environment_event.h"
#include "capture/etl_file.h"
#include "capture/graphics_providers.h"
#include "capture/graphics_watch.h"
#include "capture/helper_file.h"
#include "capture/kernel_session.h"
#include "capture/managed_code.h"
#include "capture/recording_limit.h"
#include "capture/services.h"
#include "capture/session_names.h"
#include "capture/system_providers.h"

#include <windows.h>

namespace kprof
{
namespace
{
// Each CPU always has a half-filled buffer: the smaller they are, the less memory sits idle.
constexpr ULONG kBufferKb = 256;
// Many times what an inventory takes, in case the program is killed and nobody stops the session.
constexpr ULONG kMaxInventoryMb = 512;
constexpr uint32_t kMinMegabytes = 32, kMaxMegabytes = 4096;

// Records in `file` the processes, threads, images and GPU contexts that exist now, plus the PC
// settings. The ones logged when the recording started may have been overwritten, and without them
// addresses would have no names.
Result<void> recordInventory(const std::filesystem::path& file, const KernelSession& kernel, GraphicsWatch* graphics, CaptureProfile profile, std::vector<std::string>& warnings)
{
    TRACEHANDLE session = 0;
    auto open = [&]
    {
        SessionProperties properties(file.wstring());
        properties->LogFileMode = EVENT_TRACE_SYSTEM_LOGGER_MODE | EVENT_TRACE_FILE_MODE_SEQUENTIAL;
        properties->BufferSize = kBufferKb;
        properties->MinimumBuffers = 64;
        properties->MaximumBuffers = 512;
        properties->MaximumFileSize = kMaxInventoryMb;
        properties->EnableFlags = kInventoryFlags | (profile == CaptureProfile::Diagnose ? kFileNameFlag : 0);
        return StartTraceW(&session, kInventorySessionName, properties.get());
    };
    ULONG status = open();
    if (status == ERROR_ALREADY_EXISTS)
    {
        stopSessionNamed(kInventorySessionName);
        status = open();
    }
    if (status != ERROR_SUCCESS) return fail(describeWin32(status));

    // Asking Windows for the GPU contexts holds up the game, so it is only done if `graphics` cannot give them.
    if (profile != CaptureProfile::Cpu && (!graphics || !graphics->copyTo(session)))
    {
        enableGraphicsState(session, warnings);
        captureGraphicsState(session, warnings);
    }
    if (profile == CaptureProfile::Diagnose)
    {
        enableProcessorState(session, warnings);
        captureProcessorState(session, warnings);
    }
    if (ULONG s = writeEnvironment(session, kernel.describe("snapshot")); s != ERROR_SUCCESS)
        warnings.push_back("The snapshot does not include the PC settings: " + describeWin32(s));
    if (profile != CaptureProfile::Cpu) writeWindows(session);
    writeServices(session, queryServices());

    SessionProperties counters;
    status = controlSession(session, counters, EVENT_TRACE_CONTROL_STOP);
    if (status != ERROR_SUCCESS) return fail(describeWin32(status));
    if (counters->EventsLost || counters->LogBuffersLost)
        warnings.push_back("Windows could not list all that was open when the snapshot was saved: some programs or functions may have no name.");
    return {};
}
}

struct FlightRecorder::State
{
    KernelSession kernel;
    std::unique_ptr<GraphicsWatch> graphics;        // empty if Windows did not allow it, or with CaptureProfile::Cpu
    CaptureProfile profile = CaptureProfile::Diagnose;
    uint64_t bytes = 0;             // the largest size of a snapshot, without the inventory
};

FlightRecorder::FlightRecorder(std::unique_ptr<State> state) : state_(std::move(state)) {}
FlightRecorder::FlightRecorder(FlightRecorder&&) noexcept = default;
FlightRecorder& FlightRecorder::operator=(FlightRecorder&&) noexcept = default;
FlightRecorder::~FlightRecorder() = default;

const std::vector<std::string>& FlightRecorder::warnings() const { return state_->kernel.warnings(); }
bool FlightRecorder::mark() { return state_->kernel.mark(); }

Result<FlightRecorder> FlightRecorder::start(const RecorderOptions& options)
{
    if (options.megabytes < kMinMegabytes || options.megabytes > kMaxMegabytes)
        return fail("Recorder memory must be between 32 and 4096 MB.");
    MEMORYSTATUSEX memory{ sizeof(memory) };
    if (GlobalMemoryStatusEx(&memory) && ((uint64_t)options.megabytes << 20) > memory.ullTotalPhys / 4)
        return fail("The recorder cannot reserve more than a quarter of the PC's memory.");

    auto state = std::make_unique<State>();
    KernelSession::Options session;
    session.profile = options.profile;
    session.sampleHz = options.sampleHz;
    session.counters = options.counters;
    session.extras = options.extras;
    session.bufferKb = kBufferKb;
    session.minBuffers = session.maxBuffers = options.megabytes * 1024 / kBufferKb;
    if (auto started = state->kernel.start(session); !started) return std::unexpected(started.error());
    if (options.profile != CaptureProfile::Cpu)
    {
        if (auto graphics = GraphicsWatch::start()) state->graphics = std::move(*graphics);
        else state->kernel.warnings().push_back("Each time that it saves, the game will stop for some 20 ms: " + graphics.error().message);
    }
    state->profile = options.profile;
    state->bytes = (uint64_t)options.megabytes << 20;
    return FlightRecorder(std::move(state));
}

Result<SnapshotSummary> FlightRecorder::snapshot(const std::filesystem::path& output)
{
    KernelSession& kernel = state_->kernel;
    if (!kernel.handle()) return fail("The recorder is stopped.");

    std::error_code error;
    const std::wstring file = std::filesystem::absolute(output, error).wstring();
    if (error) return fail("The output path is not valid.");
    // Checked first: running out of space halfway would leave the disk full until the file is deleted.
    const auto space = std::filesystem::space(std::filesystem::path(file).parent_path(), error);
    if (error) return fail("Could not open the folder for the snapshot: " + describeWin32((unsigned long)error.value()));
    const auto limit = recordingLimit(space.available, space.capacity, 1, {});
    if (!limit || limit->hard < state_->bytes)
        return fail("There is not enough free disk space for the snapshot.");
    const bool existed = std::filesystem::exists(file, error);
    const HelperFile inventory(file + kInventoryExtension);
    SnapshotSummary summary;

    // The inventory goes before the flush: if a process ends in between, its end event is still in
    // memory. The other way around, it would have no name.
    Result<void> listed;
    if (inventory.file) listed = recordInventory(inventory.file->path(), kernel, state_->graphics.get(), state_->profile, summary.warnings);
    else listed = fail(describeWin32(inventory.file.error()));
    kernel.interval().announce();       // its initial event may have been overwritten too

    if (!kernel.catchUp()) summary.warnings.push_back("The network traffic and the mouse of the last moments may be missing.");
    SessionProperties flushed(file);
    if (ULONG status = controlSession(kernel.handle(), flushed, EVENT_TRACE_CONTROL_FLUSH); status != ERROR_SUCCESS)
    {
        // Half a snapshot cannot be opened, and it would only take up space.
        if (!existed) std::filesystem::remove(file, error);
        return fail("Could not save the snapshot: " + describeWin32(status));
    }
    summary.eventsLost = flushed->EventsLost;

    if (listed) listed = appendTrace(file, inventory.file->path());
    if (!listed) summary.warnings.push_back("Snapshot without process or module names: " + listed.error().message);
    summary.seconds = snapshotSeconds(file);
    if (state_->profile == CaptureProfile::Diagnose) appendManagedCode(file, kBufferKb, limit->hard, summary.warnings);
    return summary;
}

uint32_t FlightRecorder::eventsLost()
{
    SessionProperties now;
    return controlSession(state_->kernel.handle(), now, EVENT_TRACE_CONTROL_QUERY) == ERROR_SUCCESS ? now->EventsLost : 0;
}

Result<void> FlightRecorder::stop()
{
    state_->graphics.reset();
    SessionProperties counters;
    if (ULONG status = state_->kernel.stop(counters); status != ERROR_SUCCESS)
        return fail("Could not stop the recorder: " + describeWin32(status));
    return {};
}
}

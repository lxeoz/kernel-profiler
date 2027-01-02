#include "capture/kernel_session.h"
#include "base/event_sources.h"
#include "capture/disks.h"
#include "capture/environment_event.h"
#include "capture/graphics_providers.h"
#include "capture/managed_code.h"
#include "capture/new_file.h"
#include "capture/services.h"
#include "capture/session_names.h"
#include "capture/system_providers.h"

#include <tlhelp32.h>
#include <algorithm>
#include <optional>
#include <utility>

namespace kprof
{
namespace
{
constexpr uint32_t kMinHz = 1, kMaxHz = 8000;      // the shortest interval of the kernel is about 0.122 ms
constexpr ULONG kDefaultInterval = 10'000;         // 1 ms, in 100 ns units

bool enablePrivilege(const wchar_t* name)
{
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &raw)) return false;
    UniqueHandle token(raw);
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    // AdjustTokenPrivileges succeeds even if it grants nothing: only GetLastError tells.
    return LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)
        && AdjustTokenPrivileges(token.get(), FALSE, &tp, 0, nullptr, nullptr)
        && GetLastError() == ERROR_SUCCESS;
}

ULONG writeInterval(ULONG interval)
{
    TRACE_PROFILE_INTERVAL value{ 0, interval };
    return TraceSetInformation(0, TraceSampledProfileIntervalInfo, &value, sizeof(value));
}

// In the registry while the interval is changed: what it was, and what the capture set.
constexpr wchar_t kNoteKey[] = L"SOFTWARE\\Kernel-Profiler";
constexpr wchar_t kNoteValue[] = L"SamplingInterval";
struct IntervalNote
{
    ULONG previous = 0, changedTo = 0;
};

std::optional<IntervalNote> readNote()
{
    IntervalNote note;
    DWORD size = sizeof(note);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kNoteKey, kNoteValue, RRF_RT_REG_BINARY, nullptr, &note, &size) != ERROR_SUCCESS
        || size != sizeof(note) || !note.previous) return std::nullopt;
    return note;
}

void writeNote(const IntervalNote& note)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kNoteKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(key, kNoteValue, 0, REG_BINARY, reinterpret_cast<const BYTE*>(&note), sizeof(note));
    RegCloseKey(key);
}

void eraseNote() { RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kNoteKey, 0, 0); }

// An entry saying that something was recorded, so that the analysis can tell "there was none" from "it was not recorded".
Environment::value_type recorded(const char* key) { return { key, "on" }; }

ULONG kernelFlags(CaptureProfile profile, const CaptureExtras& extras)
{
    ULONG flags = kInventoryFlags | EVENT_TRACE_FLAG_PROFILE | EVENT_TRACE_FLAG_CSWITCH | EVENT_TRACE_FLAG_DISPATCHER
        | EVENT_TRACE_FLAG_DPC | EVENT_TRACE_FLAG_INTERRUPT;
    if (profile != CaptureProfile::Cpu)
        flags |= EVENT_TRACE_FLAG_DISK_IO | EVENT_TRACE_FLAG_DISK_IO_INIT | EVENT_TRACE_FLAG_MEMORY_HARD_FAULTS;
    if (profile == CaptureProfile::Diagnose)
    {
        flags |= kFileNameFlag;
        if (extras.files) flags |= EVENT_TRACE_FLAG_FILE_IO | EVENT_TRACE_FLAG_FILE_IO_INIT;    // the end of each call, and its start
        if (extras.allocations) flags |= EVENT_TRACE_FLAG_VIRTUAL_ALLOC;
    }
    return flags;
}

ULONG enableStacks(TRACEHANDLE session, CaptureProfile profile, const CaptureExtras& extras)
{
    std::vector<CLASSIC_EVENT_ID> events{ { source::PerfInfo, source::kernel_event::SampledProfile, {} } };
    if (profile == CaptureProfile::Diagnose)
    {
        // The stacks of wakes are essential to find causes, and cost little. Those of context switches cost Windows several times
        // more: it walks the whole stack twice, once for the kernel and once for the program.
        events.push_back({ source::Thread, source::kernel_event::ReadyThread, {} });
        if (extras.waits) events.push_back({ source::Thread, source::kernel_event::ContextSwitch, {} });
        if (extras.allocations) events.push_back({ source::PageFault, source::kernel_event::VirtualAlloc, {} });
    }
    return TraceSetInformation(session, TraceStackTracingInfo, events.data(), (ULONG)(events.size() * sizeof(events[0])));
}

// Records how much memory each process has, twice a second. Its flag is not documented.
ULONG enableProcessMemory(TRACEHANDLE session)
{
    constexpr size_t kGroup = 1;                            // the flags come in eight groups
    constexpr ULONG kWorkingSets = 0x00800000;
    ULONG groups[8]{}, size = 0;
    if (ULONG s = TraceQueryInformation(session, TraceSystemTraceEnableFlagsInfo, groups, sizeof(groups), &size); s != ERROR_SUCCESS) return s;
    groups[kGroup] |= kWorkingSets;
    return TraceSetInformation(session, TraceSystemTraceEnableFlagsInfo, groups, sizeof(groups));
}
}

SampleInterval::~SampleInterval()
{
    if (changed_ && writeInterval(previous_) == ERROR_SUCCESS) eraseNote();
}

ULONG SampleInterval::set(ULONG interval)
{
    TRACE_PROFILE_INTERVAL found{};
    ULONG size = 0;
    bool known = TraceQueryInformation(0, TraceSampledProfileIntervalInfo, &found, sizeof(found), &size) == ERROR_SUCCESS && found.Interval;
    current_ = previous_ = known ? found.Interval : kDefaultInterval;
    // A note left by a killed capture applies if the value found is the one that capture had set.
    // Otherwise somebody else has changed it since.
    if (auto note = readNote(); note && note->changedTo == previous_) previous_ = note->previous;

    // Noted before the change, because the program can be killed in between.
    if (previous_ != interval) writeNote({ previous_, interval });
    const ULONG status = writeInterval(interval);
    if (status == ERROR_SUCCESS) current_ = interval;
    changed_ = current_ != previous_;
    if (!changed_) eraseNote();
    return status;
}

namespace
{
// Returns whether it was put back.
bool restoreInterval(const IntervalNote& note)
{
    TRACE_PROFILE_INTERVAL found{};
    ULONG size = 0;
    const bool known = TraceQueryInformation(0, TraceSampledProfileIntervalInfo, &found, sizeof(found), &size) == ERROR_SUCCESS;
    // If somebody has changed it since, it stays as it is.
    const bool ours = known && found.Interval == note.changedTo, restored = ours && writeInterval(note.previous) == ERROR_SUCCESS;
    if (!ours || restored) eraseNote();
    return restored;
}

bool anotherOneRunning()
{
    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length == MAX_PATH) return true;             // cannot tell: assume that there is
    const std::wstring own = std::filesystem::path(path).filename().wstring();
    const UniqueHandle all(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{ .dwSize = sizeof(entry) };
    if (!all || !Process32FirstW(all.get(), &entry)) return true;
    do if (entry.th32ProcessID != GetCurrentProcessId() && CompareStringOrdinal(entry.szExeFile, -1, own.c_str(), -1, TRUE) == CSTR_EQUAL) return true;
    while (Process32NextW(all.get(), &entry));
    return false;
}
}

KilledCapture cleanUpKilledCapture()
{
    KilledCapture found;
    CaptureLock lock;
    const DWORD locked = enablePrivilege(SE_SYSTEM_PROFILE_NAME) ? lock.acquire() : ERROR_ACCESS_DENIED;
    if (locked != ERROR_SUCCESS)
    {
        found.state = locked == ERROR_ALREADY_EXISTS ? KilledCapture::State::Live : KilledCapture::State::Denied;
        return found;
    }
    auto stop = [&](const wchar_t* name) {
        SessionProperties session;
        const ULONG status = stopSessionNamed(name, session);
        if (status == ERROR_WMI_INSTANCE_NOT_FOUND) return;
        // ERROR_LOG_FILE_FULL: it stopped, but the last buffers did not fit.
        if (status != ERROR_SUCCESS && status != ERROR_LOG_FILE_FULL) { found.problem = "Could not end the recording that was left behind: " + describeWin32(status); return; }
        found.recording = true;
        if (name == kSessionName) found.file = session.file();
    };
    for (const wchar_t* name : kHelperSessions) stop(name);
    stop(kSessionName);
    found.reopened = !found.file.empty() && NewFile::recover(found.file);
    found.counters = CounterCapture::recover();
    if (const auto note = readNote()) found.rate = restoreInterval(*note);
    if (found.recording || found.counters || found.rate) found.state = KilledCapture::State::Undone;
    return found;
}

bool captureLeftBehind()
{
    CaptureLock lock;
    const DWORD locked = lock.acquire();
    if (locked == ERROR_ALREADY_EXISTS || (locked != ERROR_SUCCESS && anotherOneRunning())) return false;
    return sessionExists(kSessionName) || std::ranges::any_of(kHelperSessions, sessionExists) || CounterCapture::leftBehind() || readNote();
}

void SampleInterval::announce()
{
    // The kernel only logs it when it changes: move it by 0.1 us and put it back.
    writeInterval(current_ + 1);
    writeInterval(current_);
}

KernelSession::~KernelSession() { stop(last_); }

ULONG KernelSession::open(const Options& options)
{
    SessionProperties properties(options.file);
    if (options.file.empty()) properties->LogFileNameOffset = 0;
    properties->LogFileMode = EVENT_TRACE_SYSTEM_LOGGER_MODE
        | (options.file.empty() ? EVENT_TRACE_BUFFERING_MODE : EVENT_TRACE_FILE_MODE_SEQUENTIAL);
    properties->BufferSize = options.bufferKb;
    properties->MinimumBuffers = options.minBuffers;
    properties->MaximumBuffers = options.maxBuffers;
    properties->MaximumFileSize = options.maxFileMb;
    // No FlushTimer: it would write out the half-empty buffers of every CPU each time.
    properties->EnableFlags = kernelFlags(options.profile, options.extras);
    return StartTraceW(&session_, kSessionName, properties.get());
}

Result<void> KernelSession::start(const Options& options)
{
    if (options.sampleHz < kMinHz || options.sampleHz > kMaxHz)
        return fail("The sampling rate must be between 1 and 8000 Hz.");
    if (!enablePrivilege(SE_SYSTEM_PROFILE_NAME))
        return fail("Recording requires running as administrator.");
    // A wrong counter name is reported before anything is recorded.
    Result<CounterPlan> plan = options.counters.wanted ? queryCounters().and_then([&](const CounterAvailability& available) { return planCounters(available, options.counters.names); })
        : Result<CounterPlan>();
    if (!plan && !options.counters.names.empty()) return fail("Hardware counters: " + plan.error().message + ".");
    profile_ = options.profile;
    extras_ = profile_ == CaptureProfile::Diagnose ? options.extras : noExtras();
    sampleHz_ = options.sampleHz;

    if (DWORD locked = lock_.acquire(); locked == ERROR_ALREADY_EXISTS) return fail("Another capture is already running.");
    else if (locked != ERROR_SUCCESS) return fail("Could not prepare the capture: " + describeWin32(locked));

    // Before opening the session: querying the GPU loads its driver, which must not show in the capture.
    Environment environment = describe("recording");
    const std::string services = options.file.empty() ? std::string() : queryServices();
    if (options.profile == CaptureProfile::Diagnose) gpu_ = GpuMeter::prepare();

    if (ULONG s = interval_.set(10'000'000 / options.sampleHz); s != ERROR_SUCCESS)
        warnings_.push_back("Could not set the sampling rate: " + describeWin32(s));

    // The lock guarantees that any session with these names was left by a killed capture.
    for (const wchar_t* name : kHelperSessions) stopSessionNamed(name);
    ULONG status = open(options);
    if (status == ERROR_ALREADY_EXISTS)
    {
        stopSessionNamed(kSessionName);
        status = open(options);
    }
    if (status == ERROR_NO_SYSTEM_RESOURCES)
        return fail("Windows has no resources for another kernel session (it allows 8 at once). Close another tracing tool.");
    if (status != ERROR_SUCCESS)
        return fail("Could not start the capture: " + describeWin32(status));

    if (ULONG s = enableStacks(session_, options.profile, options.extras); s != ERROR_SUCCESS)
        warnings_.push_back("Capturing without call stacks: " + describeWin32(s));
    if (ULONG s = marks_.open(session_); s != ERROR_SUCCESS)
        warnings_.push_back("The moments that you mark will not be recorded: " + describeWin32(s));
    CounterCapture::recover();
    if (options.counters.wanted)
    {
        if (auto counting = plan ? counters_.start(session_, *plan) : std::unexpected(plan.error()); !counting)
            warnings_.push_back("Recording without hardware counters: " + counting.error().message + ".");
        counters_.describe(environment);
    }
    if (options.profile != CaptureProfile::Cpu)
    {
        enableGraphicsProviders(session_, options.profile == CaptureProfile::Diagnose, warnings_);
        // In memory it would be overwritten, and each snapshot asks again.
        if (!options.file.empty()) captureGraphicsState(session_, warnings_);
    }
    if (options.profile == CaptureProfile::Diagnose)
    {
        enableSystemProviders(session_, warnings_);
        captureProcessorState(session_, warnings_);
        enableManagedCode(session_, warnings_);
        if (audio_ = enableAudioProvider(session_, warnings_); audio_) environment.push_back(recorded("capture_audio"));
        if (pipelines_ = enablePipelines(session_, warnings_); pipelines_) environment.push_back(recorded("capture_pipelines"));
        if (priorities_ = enablePriorityChanges(session_, warnings_); priorities_) environment.push_back(recorded("capture_priorities"));
        if (multimedia_ = enableMultimediaThreads(session_, warnings_); multimedia_) environment.push_back(recorded("capture_mmcss"));
        if (ULONG s = enableProcessMemory(session_); s != ERROR_SUCCESS)
            warnings_.push_back("Recording without the memory of each program: " + describeWin32(s));
        if (gpu_)
            if (auto started = gpu_->start(session_); !started) warnings_.push_back("Recording without the clocks of the graphics card: " + started.error().message);
        if (extras_.network)
        {
            if (auto meter = NetworkMeter::start(session_)) network_ = std::move(*meter), environment.push_back(recorded("capture_network"));
            else warnings_.push_back("Recording without the network traffic: " + meter.error().message);
        }
        if (extras_.input)
        {
            if (auto meter = InputMeter::start(session_)) input_ = std::move(*meter), environment.push_back(recorded("capture_input"));
            else warnings_.push_back("Recording without the input latency: " + meter.error().message);
        }
    }
    // In memory it would be overwritten, and each snapshot writes its own.
    if (!options.file.empty())
        if (ULONG s = writeEnvironment(session_, environment); s != ERROR_SUCCESS)
            warnings_.push_back("The trace does not include the PC settings: " + describeWin32(s));
    // If this fails, the capture only lacks which services each svchost.exe has.
    if (writesServices_ = !options.file.empty(); writesServices_) writeServices(session_, services);
    writesWindows_ = !options.file.empty() && options.profile != CaptureProfile::Cpu;
    // If this fails, the capture only lacks which screen the game was on.
    if (writesWindows_) writeWindows(session_);
    return {};
}

ULONG KernelSession::stop(SessionProperties& counters)
{
    if (!session_) return ERROR_WMI_INSTANCE_NOT_FOUND;
    gpu_.reset();
    network_.reset();
    input_.reset();
    marks_.close();
    if (std::exchange(writesWindows_, false)) writeWindows(session_);
    if (std::exchange(writesServices_, false)) writeServices(session_, queryServices());      // some may have started meanwhile
    return controlSession(std::exchange(session_, 0), counters, EVENT_TRACE_CONTROL_STOP);
}

Environment KernelSession::describe(const char* mode) const
{
    Environment environment = queryEnvironment();
    environment.emplace_back("capture_profile", profileName(profile_));
    environment.emplace_back("capture_mode", mode);
    environment.emplace_back("sample_hz", std::to_string(sampleHz_));
    if (profile_ == CaptureProfile::Diagnose) environment.append_range(queryDisks());      // only useful with the paths of files
    if (network_) environment.push_back(recorded("capture_network"));
    if (input_) environment.push_back(recorded("capture_input"));
    if (extras_.files) environment.push_back(recorded("capture_files"));
    if (extras_.waits) environment.push_back(recorded("capture_waits"));
    if (extras_.allocations) environment.push_back(recorded("capture_allocations"));
    if (audio_) environment.push_back(recorded("capture_audio"));
    if (pipelines_) environment.push_back(recorded("capture_pipelines"));
    if (priorities_) environment.push_back(recorded("capture_priorities"));
    if (multimedia_) environment.push_back(recorded("capture_mmcss"));
    counters_.describe(environment);
    return environment;
}
}

#pragma once
#include "base/error.h"
#include "capture/capture_lock.h"
#include "capture/capture_profile.h"
#include "capture/environment.h"
#include "capture/gpu_meter.h"
#include "capture/hardware_counters.h"
#include "capture/input_meter.h"
#include "capture/mark_writer.h"
#include "capture/network_meter.h"
#include "capture/session_properties.h"

#include <filesystem>
#include <string>
#include <vector>

namespace kprof
{
// Processes, threads and images. No system configuration, because it includes the PC name.
constexpr ULONG kInventoryFlags = EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD | EVENT_TRACE_FLAG_IMAGE_LOAD
    | EVENT_TRACE_FLAG_NO_SYSCONFIG;

// Paths of the files as they are opened and deleted, and of all those still open when the session stops.
constexpr ULONG kFileNameFlag = EVENT_TRACE_FLAG_DISK_FILE_IO;

// The sampling interval is system-wide, so the destructor restores the previous value. If the program
// is killed it stays changed: the previous value is also noted in the registry, in a key that
// disappears on reboot just like the interval itself, and the next capture recovers it.
class SampleInterval
{
public:
    SampleInterval() = default;
    SampleInterval(const SampleInterval&) = delete;
    SampleInterval& operator=(const SampleInterval&) = delete;
    ~SampleInterval();

    ULONG set(ULONG interval);
    void announce();            // makes the kernel log the value in the open sessions

private:
    ULONG previous_ = 0, current_ = 0;
    bool changed_ = false;
};

// What a capture that was killed had left behind, and has been undone.
struct KilledCapture
{
    // Live: another capture is running, and nothing was touched. Denied: this program is not an administrator.
    enum class State : uint8_t { Nothing, Undone, Live, Denied };
    State state = State::Nothing;
    bool recording = false;             // it was still recording
    std::filesystem::path file;         // where; empty if it was in memory
    bool reopened = false;              // that file could only be opened by administrators, and now has the permissions of its folder
    bool rate = false, counters = false;        // the sampling rate, and what triggers the samples, have been put back
    std::string problem;                // what could not be undone; empty if nothing
};
// Ends the sessions that were left open, and restores the sampling interval and the sampled counter.
KilledCapture cleanUpKilledCapture();
// Whether a killed capture left anything behind. Works without administrator rights, but then it cannot tell whether a running
// program with this same name is recording, and assumes that it is.
bool captureLeftBehind();

// The kernel session of the program, used to record both to a file and in memory. It checks permissions,
// prevents two at once, replaces the one left by a killed capture and leaves the system as it was.
class KernelSession
{
public:
    struct Options
    {
        CaptureProfile profile = CaptureProfile::Diagnose;
        uint32_t sampleHz = 1000;
        std::wstring file;              // empty = in memory
        ULONG bufferKb = 1024;
        ULONG minBuffers = 64, maxBuffers = 512;
        ULONG maxFileMb = 0;            // when reached, Windows stops the session; 0 = no limit
        CounterRequest counters;
        CaptureExtras extras;           // only with Diagnose
    };

    KernelSession() = default;
    KernelSession(const KernelSession&) = delete;
    KernelSession& operator=(const KernelSession&) = delete;
    ~KernelSession();

    Result<void> start(const Options& options);
    ULONG stop(SessionProperties& counters);

    TRACEHANDLE handle() const { return session_; }
    SampleInterval& interval() { return interval_; }
    // The traffic and the mouse are written a moment after they happen. Call this before saving, to write what is pending. False if
    // Windows did not deliver it in time.
    bool catchUp()
    {
        const bool network = !network_ || network_->catchUp(), input = !input_ || input_->catchUp();
        return network && input;
    }
    bool mark() { return marks_.write(); }      // records that the user noticed something just now; false if it could not be written
    std::vector<std::string>& warnings() { return warnings_; }
    // The settings of the PC and those of the recording.
    Environment describe(const char* mode) const;

private:
    ULONG open(const Options& options);

    CaptureLock lock_;                  // released last: covers the whole life of the session
    SampleInterval interval_;
    CounterCapture counters_;
    TRACEHANDLE session_ = 0;
    std::unique_ptr<NetworkMeter> network_;     // these write into the session until it stops
    std::unique_ptr<InputMeter> input_;
    std::unique_ptr<GpuMeter> gpu_;
    MarkWriter marks_;
    CaptureProfile profile_ = CaptureProfile::Diagnose;
    uint32_t sampleHz_ = 0;
    CaptureExtras extras_;
    bool audio_ = false;                // whether sound cuts are being recorded
    bool pipelines_ = false;            // whether the creation of pipelines is being recorded
    bool priorities_ = false;           // whether the changes of priority are being recorded
    bool multimedia_ = false;           // whether the threads that join MMCSS are being recorded
    bool writesServices_ = false;       // like the next one, but also with CaptureProfile::Cpu
    bool writesWindows_ = false;        // only when recording to a file: in memory it would be overwritten, and each snapshot writes its own
    std::vector<std::string> warnings_;
    SessionProperties last_;            // reserved in advance, so that stopping cannot fail for lack of memory
};
}

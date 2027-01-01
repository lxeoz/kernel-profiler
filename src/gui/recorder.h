#pragma once
#include "base/error.h"
#include "base/unique_handle.h"
#include "remote/pipe.h"
#include "remote/recording_messages.h"

#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace kprof::gui
{
enum class CaptureKind : uint8_t { Diagnose, Light, CpuOnly };
const char* profileName(CaptureKind kind);

// The state of a recording in progress, as the window shows it.
struct RecorderStatus
{
    bool ready = false;                 // permission has been given: starting is immediate and hotkeys work
    bool memory = false;                // only the latest seconds are kept
    uint32_t countdown = 0;             // seconds until it starts
    remote::LiveStatus live;
    std::deque<float> frameMs;          // the longest frame of each tenth of a second; the latest last
    remote::HotkeyState record{}, save{}, mark{};
};

// Something that happened in kprof.exe, handed over to the interface thread.
struct RecorderEvent
{
    // Ending: it has been told to stop and is saving. Stopped: nothing else will come from this recording.
    enum class Kind : uint8_t { Started, Marked, Ending, Saved, Watched, Stopped, Problem, Recovered, Lost, Played, Slow };
    Kind kind{};
    remote::SavedCapture saved;         // with Saved
    std::filesystem::path file;         // with Saved
    remote::WatchSummary watched;       // with Watched, at the end of a recording in memory
    remote::Recovered recovered;        // with Recovered: what an earlier kprof.exe left behind when it died
    std::string text;                   // with Problem and with Lost, which means that kprof.exe has died
    bool goesOn = false;                // with Problem: the recording continues
    bool memory = false;                // with Started: only the latest seconds are kept
    int64_t at = 0;                     // with Started and Stopped: when, as QueryPerformanceCounter gives it
    remote::PlayedGame played;          // with Played, about once per second in memory
    std::string game;                   // with Played
    remote::SlowFrames slow;            // with Slow
};

// Records through the kprof.exe next to this program. Only kprof.exe is elevated, once, and it runs
// until this program ends; this class just tells it what to do. If this program dies, kprof.exe
// notices, saves the recording and ends.
class Recorder
{
public:
    enum class Stage : uint8_t { Idle, Starting, Countdown, Recording, Stopping };

    explicit Recorder(std::function<void()> onChange) : onChange_(std::move(onChange)) {}
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // What the hotkeys and start() use. Changing the folder means asking for permission again.
    void configure(const std::filesystem::path& folder, const remote::RecordingSettings& settings);
    // Asks for permission without recording yet, so that the hotkeys work from then on.
    Result<void> connect(HWND owner);
    Result<void> start(HWND owner);
    void stop();
    void saveNow();                     // for recordings in memory
    // Ends a recording that an earlier kprof.exe left running when it died, asking for permission if needed. The answer is a Recovered event.
    Result<void> endLeftBehind(HWND owner);

    Stage stage() const;
    std::chrono::seconds elapsed() const;
    std::chrono::seconds limit() const { return limit_; }   // of the last recording; 0 = none
    RecorderStatus status() const;
    std::vector<RecorderEvent> takeEvents();

private:
    struct Link
    {
        std::unique_ptr<remote::Pipe> pipe;
        UniqueHandle proof;             // proves to kprof.exe that this program can write in the folder
        UniqueHandle abandon;           // set when this program is closing or has changed folder, to stop waiting for kprof.exe
        std::filesystem::path folder;   // where it writes
        bool asking = true;             // the permission prompt may be on screen
    };
    // Sends the order, or keeps it until there is permission.
    Result<void> reach(HWND owner, std::optional<remote::Message> order);
    void run(HWND owner, std::shared_ptr<Link> link, std::wstring program, std::wstring arguments, std::filesystem::path folder);
    void handle(const remote::Message& message, const std::filesystem::path& folder);
    void finish(std::string problem);
    void leaveOldFolder();              // call it with the mutex held
    void send(const remote::Message& message);

    std::function<void()> onChange_;
    std::chrono::seconds limit_{};                      // interface thread only
    mutable std::mutex mutex_;
    std::filesystem::path folder_;                      // changed only by the interface thread, which can read it without the mutex
    remote::RecordingSettings settings_;
    std::shared_ptr<Link> link_;                        // while kprof.exe is, or may be, there
    std::optional<remote::Message> pending_;            // to be sent as soon as it is ready
    Stage stage_ = Stage::Idle;
    RecorderStatus status_;
    std::string graphed_;               // the program that status_.frameMs is about
    std::chrono::steady_clock::time_point started_;
    std::vector<RecorderEvent> events_;
    std::jthread thread_;
};

// What kprof.exe can answer without elevation: whether this PC can count hardware events, and whether one that died left a
// recording running. Both start a process and wait for it, so not for the interface thread.
bool hardwareCountersAvailable();
bool recordingLeftBehind();
}

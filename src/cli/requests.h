#pragma once
#include "base/unique_handle.h"
#include "cli/options.h"
#include "cli/stop_signal.h"
#include "remote/recording_messages.h"
#include <memory>
#include <vector>

namespace kprof::cli
{
enum class Request { Stop, Snapshot, Toggle, Mark, Signaled, None };

// Everything that can stop a capture, ask for a snapshot or mark a moment: Ctrl+C, the time limit,
// events from another program, the end of the Windows session and, on demand, global hotkeys. Used
// from a single thread.
class Requests
{
public:
    // To be called before the ETW session starts, so that a Ctrl+C during startup also stops it cleanly.
    static Result<std::unique_ptr<Requests>> open(const Options& options);
    Requests();
    ~Requests();
    Requests(const Requests&) = delete;
    Requests& operator=(const Requests&) = delete;

    // Counts from when recording starts, not from when the session is prepared.
    void setLimit(std::optional<std::chrono::milliseconds> limit);
    // Global hotkeys work with the game in the foreground, which is when they are needed. Calling it
    // again replaces the previous one. `request` is what it asks for: Snapshot, Toggle or Mark.
    remote::HotkeyState listenHotkey(Request request, const remote::Hotkey& hotkey);
    // wait() returns Signaled while any of these is set.
    void alsoWaitFor(std::vector<HANDLE> handles) { others_ = std::move(handles); }
    bool listenConsole();

    // None if nothing has happened after `atMost`.
    Request wait(std::optional<std::chrono::milliseconds> atMost = {});
    // The console closed or the session is ending: Windows will kill the process shortly.
    bool mustHurry() const { return signals_.consoleClosed() || sessionEnding_; }

private:
    static LRESULT CALLBACK onWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void createWindow();
    std::optional<Request> hotkeyPressed();
    bool consoleKeyPressed() const;

    StopSignal signals_;
    UniqueHandle stopEvent_, snapshotEvent_, markEvent_;
    HANDLE console_ = nullptr;
    HWND window_ = nullptr;
    bool sessionEnding_ = false;
    std::vector<HANDLE> others_;
    std::optional<std::chrono::steady_clock::time_point> deadline_;
};
}

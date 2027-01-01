#include "cli/requests.h"
#include "base/text.h"

#include <algorithm>
#include <vector>

namespace kprof::cli
{
namespace
{
constexpr Request kHotkeyRequests[] = { Request::Snapshot, Request::Toggle, Request::Mark };
constexpr wchar_t kWindowClass[] = L"Kernel-Profiler-Requests";
HANDLE g_interrupted = nullptr;

// StopSignal decides what happens on Ctrl+C and when the console closes. This only makes it
// possible to wait for that along with the rest, so it never reports the signal as handled.
BOOL WINAPI onInterrupt(DWORD)
{
    SetEvent(g_interrupted);
    return FALSE;
}

Result<void> openEvent(const std::wstring& name, DWORD access, UniqueHandle& event)
{
    if (name.empty()) return {};
    // Opened, not created: a program that is not elevated could not set one of ours.
    event = UniqueHandle(OpenEventW(access, FALSE, name.c_str()));
    if (!event) return fail("Could not open the event " + narrow(name) + ": " + describeWin32(GetLastError()));
    return {};
}
}

Result<std::unique_ptr<Requests>> Requests::open(const Options& options)
{
    auto requests = std::make_unique<Requests>();
    if (auto opened = openEvent(options.stopEvent, SYNCHRONIZE, requests->stopEvent_); !opened)
        return std::unexpected(opened.error());
    if (auto opened = openEvent(options.snapshotEvent, SYNCHRONIZE | EVENT_MODIFY_STATE, requests->snapshotEvent_); !opened)
        return std::unexpected(opened.error());
    if (auto opened = openEvent(options.markEvent, SYNCHRONIZE | EVENT_MODIFY_STATE, requests->markEvent_); !opened)
        return std::unexpected(opened.error());
    return requests;
}

Requests::Requests()
{
    createWindow();
    // Never closed or removed: the handler runs on another thread and could use it late.
    if (g_interrupted) return;
    g_interrupted = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(onInterrupt, TRUE);
    // A parent can pass on "ignore Ctrl+C", and then no handler would ever run.
    SetConsoleCtrlHandler(nullptr, FALSE);
}

Requests::~Requests()
{
    for (Request request : kHotkeyRequests) UnregisterHotKey(nullptr, (int)request);
    if (window_) DestroyWindow(window_);
}

// Windows does not tell console programs that load user32 that the user is logging off, only their
// windows. A message-only window would not do: it gets no broadcasts.
void Requests::createWindow()
{
    WNDCLASSW type{ .lpfnWndProc = onWindowMessage, .hInstance = GetModuleHandleW(nullptr), .lpszClassName = kWindowClass };
    RegisterClassW(&type);      // fails if it already exists, which is just as good
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, type.hInstance, nullptr);
    if (window_) SetWindowLongPtrW(window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
}

LRESULT CALLBACK Requests::onWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_QUERYENDSESSION)
    {
        // Stop now: after WM_ENDSESSION the process can be killed at any moment.
        if (auto* self = reinterpret_cast<Requests*>(GetWindowLongPtrW(window, GWLP_USERDATA))) self->sessionEnding_ = true;
        return TRUE;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// Also delivers the messages sent to the window.
std::optional<Request> Requests::hotkeyPressed()
{
    for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); DispatchMessageW(&message))
        if (message.message == WM_HOTKEY) return (Request)message.wParam;
    return std::nullopt;
}

void Requests::setLimit(std::optional<std::chrono::milliseconds> limit)
{
    if (limit) deadline_ = std::chrono::steady_clock::now() + *limit;
}

remote::HotkeyState Requests::listenHotkey(Request request, const remote::Hotkey& hotkey)
{
    UnregisterHotKey(nullptr, (int)request);
    if (!hotkey.valid()) return remote::HotkeyState::Off;
    return RegisterHotKey(nullptr, (int)request, hotkey.modifiers(), hotkey.virtualKey()) ? remote::HotkeyState::Working : remote::HotkeyState::Taken;
}

bool Requests::listenConsole()
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(input, &mode)) console_ = input;
    return console_ != nullptr;
}

Request Requests::wait(std::optional<std::chrono::milliseconds> atMost)
{
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> until = deadline_;
    if (atMost) until = std::min(until.value_or(Clock::time_point::max()), Clock::now() + *atMost);
    auto remaining = [&]() -> DWORD
    {
        if (!until) return INFINITE;
        auto left = std::chrono::ceil<std::chrono::milliseconds>(*until - Clock::now());
        return left.count() > 0 ? (DWORD)left.count() : 0;
    };

    for (;;)
    {
        if (sessionEnding_) return Request::Stop;
        std::vector<HANDLE> handles{ g_interrupted };
        for (HANDLE h : { stopEvent_.get(), snapshotEvent_.get(), markEvent_.get(), console_ })
            if (h) handles.push_back(h);
        const size_t own = handles.size();
        handles.insert(handles.end(), others_.begin(), others_.end());

        DWORD result = MsgWaitForMultipleObjectsEx((DWORD)handles.size(), handles.data(), remaining(), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_TIMEOUT && remaining() == 0) return until == deadline_ ? Request::Stop : Request::None;
        if (result == WAIT_FAILED) return Request::Stop;    // ending early beats being unable to stop
        if (result == WAIT_OBJECT_0 + handles.size())
        {
            if (const auto request = hotkeyPressed()) return *request;
            continue;
        }
        if (result >= WAIT_OBJECT_0 + handles.size()) continue;

        if (result - WAIT_OBJECT_0 >= own) return Request::Signaled;
        HANDLE signaled = handles[result - WAIT_OBJECT_0];
        if (signaled == g_interrupted)
        {
            signals_.wait(std::chrono::seconds(1));         // until StopSignal has seen it too
            return Request::Stop;
        }
        if (signaled == stopEvent_.get()) return Request::Stop;
        if (signaled == snapshotEvent_.get() || signaled == markEvent_.get())
        {
            ResetEvent(signaled);                           // in case it is manual-reset
            return signaled == markEvent_.get() ? Request::Mark : Request::Snapshot;
        }
        if (consoleKeyPressed()) return Request::Snapshot;
    }
}

bool Requests::consoleKeyPressed() const
{
    INPUT_RECORD records[64];
    DWORD count = 0;
    if (!ReadConsoleInputW(console_, records, (DWORD)std::size(records), &count)) return false;
    return std::any_of(records, records + count, [](const INPUT_RECORD& r)
    {
        return r.EventType == KEY_EVENT && r.Event.KeyEvent.bKeyDown
            && (r.Event.KeyEvent.wVirtualKeyCode == VK_SPACE || r.Event.KeyEvent.wVirtualKeyCode == VK_RETURN);
    });
}
}

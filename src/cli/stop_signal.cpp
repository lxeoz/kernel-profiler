#include "cli/stop_signal.h"

#include <windows.h>
#include <atomic>

namespace kprof::cli
{
namespace
{
HANDLE g_event = nullptr;
std::atomic<bool> g_closed = false;

BOOL WINAPI onConsoleEvent(DWORD type)
{
    bool closing = type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT;
    if (closing) g_closed = true;
    SetEvent(g_event);
    // When the console closes, Windows kills the process as soon as this returns:
    // give the main thread time to stop the session and exit.
    if (closing) Sleep(INFINITE);
    return TRUE;
}
}

StopSignal::StopSignal()
{
    // Never closed: the handler runs on another thread and could use it late.
    if (!g_event) g_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ResetEvent(g_event);
    SetConsoleCtrlHandler(onConsoleEvent, TRUE);
}

StopSignal::~StopSignal()
{
    // Removing the handler waits for it to finish, and once the console closes it sleeps forever.
    if (!g_closed) SetConsoleCtrlHandler(onConsoleEvent, FALSE);
}

bool StopSignal::consoleClosed() const { return g_closed; }

void StopSignal::wait(std::optional<std::chrono::milliseconds> limit)
{
    WaitForSingleObject(g_event, limit ? (DWORD)limit->count() : INFINITE);
}
}

#include "cli/live_watch.h"
#include "analysis/program_choice.h"
#include "base/clock.h"
#include "base/text.h"

#include <algorithm>

namespace kprof::cli
{
namespace
{
// Programs with a window that covers a whole screen, as games do. Maximized windows do not count, since
// they also cover it when the taskbar hides, nor do the transparent ones of overlays.
std::unordered_set<uint32_t> programsThatFillAScreen()
{
    std::unordered_set<uint32_t> found;
    EnumWindows([](HWND window, LPARAM context) -> BOOL
    {
        RECT r{};
        MONITORINFO screen{ sizeof(screen) };
        if (!IsWindowVisible(window) || IsIconic(window) || IsZoomed(window) || !GetWindowRect(window, &r)) return TRUE;
        if (GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return TRUE;
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &screen)) return TRUE;
        const RECT& m = screen.rcMonitor;
        DWORD process = 0;
        if (r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom && GetWindowThreadProcessId(window, &process))
            reinterpret_cast<std::unordered_set<uint32_t>*>(context)->insert(process);
        return TRUE;
    }, (LPARAM)&found);
    return found;
}
}

std::string programName(uint32_t process)
{
    const UniqueHandle handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process));
    std::wstring path(32768, 0);
    DWORD size = (DWORD)path.size();
    if (!handle || !QueryFullProcessImageNameW(handle.get(), 0, path.data(), &size)) return "PID " + std::to_string(process);
    path.resize(size);
    return narrow(fileNameOf(path));
}

LiveWatch::LiveWatch(const SlowFrameRule& rule, uint32_t window) : window_(window), frames_(ticksPerSecond(), rule) {}

Result<std::unique_ptr<LiveWatch>> LiveWatch::start(const SlowFrameRule& rule, uint32_t window)
{
    std::unique_ptr<LiveWatch> watch(new LiveWatch(rule, window));
    auto listener = PresentListener::start();
    if (!listener) return std::unexpected(listener.error());
    watch->listener_ = std::move(*listener);
    return watch;
}

// Events arrive in batches. Left alone they take up to 3 s; asked for once per second, about 1.2 s.
// Only what is older than that is complete: closer to now, frames would seem to be missing.
int64_t LiveWatch::settled() const
{
    return currentTicks() - 2 * ticksPerSecond();
}

std::vector<LiveSlowFrame> LiveWatch::collect()
{
    std::vector<LiveSlowFrame> slow;
    for (const LivePresent& present : listener_->take())
        if (auto frame = frames_.add(present)) slow.push_back(*frame);
    return slow;
}

void LiveWatch::update()
{
    const std::vector<uint32_t> programs = frames_.programs();
    std::erase_if(names_, [&](const auto& entry) { return !std::ranges::contains(programs, entry.first); });
    for (uint32_t process : programs)
    {
        if (names_.contains(process)) continue;
        std::string name = programName(process);
        // Its name is not kept, because Windows may give its PID to another program later.
        if (process == window_ || programKind(name) != ProgramKind::Other) frames_.ignore(process);
        else names_.emplace(process, std::move(name));
    }
    frames_.updateGame(settled(), programsThatFillAScreen());
    alive_ = listener_->flush();
}

std::string LiveWatch::gameName() const
{
    const auto name = names_.find(frames_.game());
    return name == names_.end() ? std::string() : name->second;
}

LiveSecond LiveWatch::lastSecond(size_t slices) const { return frames_.lastSecond(settled(), slices); }
}

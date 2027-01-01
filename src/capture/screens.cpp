#include "capture/screens.h"
#include "capture/luid.h"

#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <algorithm>
#include <format>
#include <map>

namespace kprof
{
namespace
{
DEVMODEW modeOf(const wchar_t* device, DWORD which)
{
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(device, which, &mode)) mode.dmSize = 0;
    return mode;
}

// Finds out its graphics card and its output there.
void nameScreen(ScreenInUse& screen)
{
    D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME open{};
    wcsncpy_s(open.DeviceName, screen.device.c_str(), _TRUNCATE);
    if (!NT_SUCCESS(D3DKMTOpenAdapterFromGdiDisplayName(&open))) return;
    screen.luid = luidNumber(open.AdapterLuid);
    screen.source = open.VidPnSourceId;
    D3DKMT_CLOSEADAPTER close{ open.hAdapter };
    D3DKMTCloseAdapter(&close);
}

std::vector<ScreenInUse> placedScreens()
{
    std::vector<ScreenInUse> screens;
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i)
    {
        if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || (device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)) continue;
        const DEVMODEW mode = modeOf(device.DeviceName, ENUM_CURRENT_SETTINGS);
        if (!mode.dmSize) continue;
        ScreenInUse screen{ .device = device.DeviceName, .x = mode.dmPosition.x, .y = mode.dmPosition.y, .width = mode.dmPelsWidth, .height = mode.dmPelsHeight, .hz = mode.dmDisplayFrequency };
        nameScreen(screen);
        const bool main = device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE;
        screens.insert(main ? screens.begin() : screens.end(), std::move(screen));
    }
    return screens;
}
}

std::vector<ScreenInUse> queryScreens()
{
    std::vector<ScreenInUse> screens = placedScreens();
    for (ScreenInUse& screen : screens)
        for (DWORD i = 0;; ++i)
        {
            const DEVMODEW mode = modeOf(screen.device.c_str(), i);
            if (!mode.dmSize) break;
            if (mode.dmPelsWidth == screen.width && mode.dmPelsHeight == screen.height) screen.mostHz = std::max<uint32_t>(screen.mostHz, mode.dmDisplayFrequency);
        }
    return screens;
}

void describe(const std::vector<ScreenInUse>& screens, Environment& environment)
{
    if (screens.empty()) return;
    // The main screen also has entries of its own, as people read them.
    const ScreenInUse& main = screens[0];
    environment.emplace_back("display", std::format("{}x{}@{}", main.width, main.height, main.hz));
    if (main.mostHz) environment.emplace_back("display_max_hz", std::to_string(main.mostHz));
    for (size_t i = 0; i < screens.size(); ++i)
    {
        const ScreenInUse& s = screens[i];
        environment.emplace_back("screen_" + std::to_string(i), std::format("{:x} {} {} {} {} {} {} {}", s.luid, s.source, s.x, s.y, s.width, s.height, s.hz, s.mostHz));
    }
}

std::vector<WindowOnScreen> queryWindows()
{
    struct Largest { HMONITOR monitor = nullptr; int64_t area = 0; };
    std::map<uint32_t, Largest> programs;
    EnumWindows([](HWND window, LPARAM context) -> BOOL
    {
        constexpr int kSmallest = 200;      // pixels; smaller ones are icons, tooltips and the like
        RECT r{};
        DWORD process = 0;
        if (!IsWindowVisible(window) || IsIconic(window) || !GetWindowRect(window, &r) || r.right - r.left < kSmallest || r.bottom - r.top < kSmallest) return TRUE;
        // Skip overlays, which lie on top of other programs' windows.
        if (GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW)) return TRUE;
        if (!GetWindowThreadProcessId(window, &process)) return TRUE;
        Largest& largest = (*reinterpret_cast<std::map<uint32_t, Largest>*>(context))[process];
        if (const int64_t area = (int64_t)(r.right - r.left) * (r.bottom - r.top); area > largest.area)
            if (const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL)) largest = { monitor, area };
        return TRUE;
    }, (LPARAM)&programs);

    const std::vector<ScreenInUse> screens = placedScreens();
    std::map<HMONITOR, const ScreenInUse*> known;
    std::vector<WindowOnScreen> windows;
    for (const auto& [process, largest] : programs)
    {
        if (!largest.monitor) continue;
        const auto [entry, isNew] = known.try_emplace(largest.monitor, nullptr);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (isNew && GetMonitorInfoW(largest.monitor, &info))
            if (const auto screen = std::ranges::find(screens, std::wstring_view(info.szDevice), &ScreenInUse::device); screen != screens.end()) entry->second = &*screen;
        if (entry->second && entry->second->luid) windows.push_back({ process, entry->second->luid, entry->second->source });
    }
    return windows;
}

std::string serializeWindows(const std::vector<WindowOnScreen>& windows)
{
    std::string text;
    for (const WindowOnScreen& window : windows) text += std::format("{} {:x} {}\n", window.process, window.luid, window.source);
    return text;
}
}

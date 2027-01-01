#pragma once
#include "capture/environment.h"

#include <cstdint>

namespace kprof
{
// A screen of the desktop. Nothing here identifies the monitor itself.
struct ScreenInUse
{
    std::wstring device;                    // "\\.\DISPLAY1"; not recorded
    uint64_t luid = 0;                      // graphics card it is connected to; 0 = unknown
    uint32_t source = 0;                    // which output of that card it is, as the events of each frame call it
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0, hz = 0;
    uint32_t mostHz = 0;                    // at this resolution: it is easy to leave a faster screen at 60 Hz without noticing
};
std::vector<ScreenInUse> queryScreens();    // the main one first
void describe(const std::vector<ScreenInUse>& screens, Environment& environment);

// Which screen the largest window of each program is on. Neither the title nor the contents of a window are read.
struct WindowOnScreen
{
    uint32_t process = 0;                   // PID
    uint64_t luid = 0;
    uint32_t source = 0;
};
std::vector<WindowOnScreen> queryWindows();
std::string serializeWindows(const std::vector<WindowOnScreen>& windows);
}

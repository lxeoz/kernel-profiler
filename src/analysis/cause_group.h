#pragma once
#include "analysis/frame_blame.h"

#include <array>
#include <string_view>
#include <unordered_map>

// The few groups that causes belong to. Each one has the same color everywhere, so that the disk or a
// driver is recognized without reading.
namespace kprof
{
enum class CauseGroup : uint8_t
{
    Work,           // a thread working for the frame
    NoCpu,          // a thread ready to run, without a CPU
    Driver,
    Disk,
    Graphics,
    Pause,          // asleep, or waiting for the screen
    Unknown,
    Count
};
constexpr size_t kCauseGroups = (size_t)CauseGroup::Count;
using CauseTally = std::array<size_t, kCauseGroups>;     // how many slow frames of each

CauseGroup causeGroup(CauseCategory category, SegmentKind what);
CauseGroup causeGroup(const SlowFrame& slow);           // of its main cause
using SlowCauses = std::unordered_map<uint32_t, CauseGroup>;
SlowCauses slowCauses(const FrameBlame& blame);         // of every slow frame, by its index in Graphics::frames

std::string_view causeGroupTitle(CauseGroup group);     // "Disk"
std::string_view causeGroupKey(CauseGroup group);       // stable: "disk"
}

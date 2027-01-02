#include "analysis/cause_kind.h"
#include "analysis/process_label.h"
#include "base/text.h"

namespace kprof
{
FindingKind kindOf(CauseCategory category, SegmentKind what, bool own)
{
    switch (category)
    {
    case CauseCategory::OwnCpu:         return FindingKind::OwnWork;
    case CauseCategory::Preempted:      return own ? FindingKind::OwnThreadsCpu : FindingKind::BackgroundCpu;
    case CauseCategory::SchedulerDelay: return FindingKind::SlowWakeup;
    case CauseCategory::Interrupt:      return FindingKind::Driver;
    case CauseCategory::OtherThread:    return own ? FindingKind::OwnThread : FindingKind::OtherProgram;
    case CauseCategory::Disk:           return FindingKind::Disk;
    case CauseCategory::HardFault:      return FindingKind::PagedMemory;
    case CauseCategory::Gpu:            return what == SegmentKind::VideoMemory ? FindingKind::VideoMemoryWait : own ? FindingKind::GpuWork : FindingKind::GpuShared;
    case CauseCategory::DeliberateWait: return what == SegmentKind::Vsync ? FindingKind::MissedRefresh : what == SegmentKind::Ready ? FindingKind::Yielding : FindingKind::Sleep;
    case CauseCategory::Unknown:        break;
    }
    return FindingKind::Unexplained;
}

FindingKind kindOf(const std::optional<Recognition>& recognized, FindingKind otherwise)
{
    if (!recognized) return otherwise;
    // A wait inside the call that creates a pipeline is part of it, whoever does the work.
    if (recognized->direct && (otherwise == FindingKind::OtherProgram || otherwise == FindingKind::Sleep || otherwise == FindingKind::Yielding)) return FindingKind::Shaders;
    if (otherwise != FindingKind::OwnWork && otherwise != FindingKind::OwnThread && otherwise != FindingKind::Disk && otherwise != FindingKind::PagedMemory) return otherwise;
    switch (recognized->activity)
    {
    case Activity::Shaders:           return FindingKind::Shaders;
    case Activity::GarbageCollection: return FindingKind::GarbageCollection;
    case Activity::Memory:            return FindingKind::MemoryWork;
    case Activity::Overlay:           return FindingKind::Overlay;
    case Activity::Antivirus:
    case Activity::AntiCheat:         return FindingKind::SecurityScan;
    default:                          return otherwise;
    }
}

bool isOwnCause(uint32_t home, CauseCategory category, uint32_t process, uint32_t thread)
{
    // Without evidence of another program, the cause is counted as the game's own.
    return process == home || process == kNoIndex || (category == CauseCategory::OtherThread && thread == kNoIndex);
}

std::string groupOf(const Trace& trace, FindingKind kind, uint32_t process, Frame routine, SegmentKind what)
{
    switch (kind)
    {
    case FindingKind::BackgroundCpu:
    case FindingKind::OtherProgram:
    case FindingKind::GpuShared:
        return process < trace.processes.size() ? lowerCase(processLabel(trace.processes[process])) : "";
    case FindingKind::Driver:    return std::to_string(frameModule(routine));
    case FindingKind::OwnThread: return std::to_string((int)what);     // busy, asleep or yielding are different things
    default:                     return {};
    }
}
}

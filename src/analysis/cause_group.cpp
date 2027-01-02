#include "analysis/cause_group.h"

namespace kprof
{
CauseGroup causeGroup(CauseCategory category, SegmentKind what)
{
    switch (category)
    {
    case CauseCategory::OwnCpu:         return CauseGroup::Work;
    case CauseCategory::Preempted:
    case CauseCategory::SchedulerDelay: return CauseGroup::NoCpu;
    case CauseCategory::Interrupt:      return CauseGroup::Driver;
    // Depends on what that thread was doing.
    case CauseCategory::OtherThread:    return what == SegmentKind::Timer || what == SegmentKind::Ready ? CauseGroup::Pause : CauseGroup::Work;
    case CauseCategory::Disk:
    case CauseCategory::HardFault:      return CauseGroup::Disk;
    case CauseCategory::Gpu:            return CauseGroup::Graphics;
    case CauseCategory::DeliberateWait: return CauseGroup::Pause;
    case CauseCategory::Unknown:        break;
    }
    return CauseGroup::Unknown;
}

CauseGroup causeGroup(const SlowFrame& slow) { return slow.causes.empty() ? CauseGroup::Unknown : causeGroup(slow.category, slow.causes[0].what); }

SlowCauses slowCauses(const FrameBlame& blame)
{
    SlowCauses causes;
    for (const SequenceBlame& sequence : blame.sequences)
        for (const SlowFrame& slow : sequence.slow) causes[slow.window.frame] = causeGroup(slow);
    return causes;
}

std::string_view causeGroupTitle(CauseGroup group)
{
    switch (group)
    {
    case CauseGroup::Work:     return "CPU work";
    case CauseGroup::NoCpu:    return "No free CPU";
    case CauseGroup::Driver:   return "Driver";
    case CauseGroup::Disk:     return "Disk";
    case CauseGroup::Graphics: return "Graphics card";
    case CauseGroup::Pause:    return "Timer or screen";
    default:                   return "No clear cause";     // it may be explained in part
    }
}

std::string_view causeGroupKey(CauseGroup group)
{
    switch (group)
    {
    case CauseGroup::Work:     return "work";
    case CauseGroup::NoCpu:    return "nocpu";
    case CauseGroup::Driver:   return "driver";
    case CauseGroup::Disk:     return "disk";
    case CauseGroup::Graphics: return "graphics";
    case CauseGroup::Pause:    return "pause";
    default:                   return "unknown";
    }
}
}

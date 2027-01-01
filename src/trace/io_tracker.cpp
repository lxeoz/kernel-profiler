#include "trace/io_tracker.h"

#include <algorithm>

namespace kprof
{
void IoTracker::onDiskStart(uint64_t irp, int64_t time, uint32_t thread, IoKind kind)
{
    inFlight_[irp] = { time, thread, kind };
}

void IoTracker::onDiskEnd(uint64_t irp, int64_t time, int64_t duration, uint32_t thread, uint32_t bytes, IoKind kind, IoTarget target)
{
    inFlight_.erase(irp);
    done_.push_back({ { .t0 = time - std::clamp<int64_t>(duration, 0, time), .t1 = time, .thread = thread, .bytes = bytes, .kind = kind, .disk = target.disk }, target.file });
}

void IoTracker::onHardFault(int64_t t0, int64_t t1, uint32_t thread, uint32_t bytes, uint64_t file)
{
    if (t0 <= t1) done_.push_back({ { .t0 = t0, .t1 = t1, .thread = thread, .bytes = bytes, .kind = IoKind::HardFault }, file });
}

std::vector<IoOperation> IoTracker::finish(int64_t end, bool eventsLost, FileNames& names)
{
    if (!eventsLost)
        for (const auto& [irp, started] : inFlight_)
            if (started.time <= end) done_.push_back({ { .t0 = started.time, .t1 = end, .thread = started.thread, .kind = started.kind }, 0 });

    std::vector<IoOperation> operations;
    operations.reserve(done_.size());
    for (Done& done : done_)
    {
        // Asked for the end of the operation, when it surely had its file.
        done.operation.file = names.find(done.file, done.operation.t1);
        operations.push_back(done.operation);
    }
    done_.clear();
    std::ranges::sort(operations, [](const IoOperation& a, const IoOperation& b) { return a.t0 != b.t0 ? a.t0 < b.t0 : a.t1 < b.t1; });
    return operations;
}
}

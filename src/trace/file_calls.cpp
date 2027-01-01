#include "trace/file_calls.h"

#include <algorithm>

namespace kprof
{
namespace
{
// The two high bits of an NTSTATUS tell success, information, warning ("there are no more files") and error apart.
bool isError(uint32_t status) { return status >> 30 == 3; }
}

void FileCallTracker::onStart(FileCallEvent event, int64_t time, uint32_t thread, FileNames& names)
{
    Pending pending{ { .t0 = time, .thread = thread, .bytes = event.bytes, .kind = event.kind }, event.key };
    if (event.kind == FileCallKind::Open)
    {
        pending.call.file = names.add(std::move(event.path));
        open_[event.object] = pending.call.file;
    }
    else if (const auto known = open_.find(event.object); known != open_.end()) pending.call.file = known->second;
    inFlight_[event.irp] = pending;
}

void FileCallTracker::onEnd(const FileCallEndEvent& event, int64_t time)
{
    const auto started = inFlight_.find(event.irp);
    if (started == inFlight_.end()) return;             // it started before the capture
    Pending& pending = started->second;
    pending.call.t1 = std::max(time, pending.call.t0);
    pending.call.failed = isError(event.status);
    done_.push_back(pending);
    inFlight_.erase(started);
}

std::vector<FileCall> FileCallTracker::finish(int64_t end, bool eventsLost, FileNames& names)
{
    if (!eventsLost)
        for (auto& [irp, pending] : inFlight_)
            if (pending.call.kind == FileCallKind::Open && pending.call.t0 <= end) pending.call.t1 = end, done_.push_back(pending);
    inFlight_.clear();

    std::vector<FileCall> calls;
    calls.reserve(done_.size());
    for (Pending& pending : done_)
    {
        if (pending.call.file == kNoIndex) pending.call.file = names.find(pending.key, pending.call.t0);
        calls.push_back(pending.call);
    }
    done_ = {};
    std::ranges::sort(calls, [](const FileCall& a, const FileCall& b) { return a.t0 != b.t0 ? a.t0 < b.t0 : a.t1 > b.t1; });
    return calls;
}
}

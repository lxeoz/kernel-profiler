#pragma once
#include "model/schedule.h"
#include "trace/file_names.h"

#include <unordered_map>

namespace kprof
{
struct IoTarget
{
    uint64_t file = 0;              // key in FileNames; 0 = unknown
    uint32_t disk = kNoIndex;
};

// Disk operations and hard faults. The final event of an operation says everything, including the
// duration measured by Windows; the initial one only serves to know which ones never finished. An
// operation is identified by its IRP address, which is reused once it completes.
class IoTracker
{
public:
    void onDiskStart(uint64_t irp, int64_t time, uint32_t thread, IoKind kind);
    void onDiskEnd(uint64_t irp, int64_t time, int64_t duration, uint32_t thread, uint32_t bytes, IoKind kind, IoTarget target = {});
    void onHardFault(int64_t t0, int64_t t1, uint32_t thread, uint32_t bytes, uint64_t file = 0);

    // Operations still in flight when the trace ends are included, with t1 = end and bytes = 0: a
    // stuck disk is exactly what matters. If events were lost they are left out, because maybe only
    // their end is missing.
    std::vector<IoOperation> finish(int64_t end, bool eventsLost, FileNames& names);

private:
    struct Started { int64_t time; uint32_t thread; IoKind kind; };

    std::unordered_map<uint64_t, Started> inFlight_;    // by IRP
    struct Done { IoOperation operation; uint64_t file; };
    std::vector<Done> done_;
};
}

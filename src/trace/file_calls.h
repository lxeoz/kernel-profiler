#pragma once
#include "trace/file_names.h"
#include "trace/kernel_events.h"

#include <unordered_map>

namespace kprof
{
// Joins the start of each file system call with its end: both carry the same IRP address, which is reused once the call
// completes. Only the opening of a file gives its path; later calls just say which open file they use.
class FileCallTracker
{
public:
    void onStart(FileCallEvent event, int64_t time, uint32_t thread, FileNames& names);
    void onEnd(const FileCallEndEvent& event, int64_t time);

    // An opening still unfinished when the trace ends is included, up to that end. Other unfinished calls are not: a program
    // can leave a read waiting for hours, for example on a pipe, while it does something else. If events were lost, no
    // unfinished call is included.
    std::vector<FileCall> finish(int64_t end, bool eventsLost, FileNames& names);

private:
    struct Pending { FileCall call; uint64_t key; };

    std::unordered_map<uint64_t, Pending> inFlight_;    // by IRP
    std::unordered_map<uint64_t, uint32_t> open_;       // open file -> index of its path
    std::vector<Pending> done_;
};
}

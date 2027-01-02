#pragma once
#include "model/trace.h"
#include "trace/kernel_events.h"

#include <unordered_map>

namespace kprof
{
class ImageMap;

// Processes and threads over the capture. Windows reuses PIDs and TIDs, so the index of an id
// depends on the time. First record the events in time order, then call finish(), then query.
//
// Rundowns can arrive at any moment: what only appears in one existed before it, and repeating
// one changes nothing.
class Directory
{
public:
    static constexpr uint32_t kIdleThread = 0;      // index of the thread that groups all idle threads
    static constexpr uint32_t kUnknownId = UINT32_MAX;

    Directory();

    void onProcess(const ProcessEvent& event, Phase phase, int64_t time);
    void onThread(const ThreadEvent& event, Phase phase, int64_t time);
    // Process of a thread according to some other event. Only used if nothing better describes it.
    void hint(uint32_t tid, uint32_t pid);
    // A service that runs in that process. The names given here take the place of the one in its command line.
    void onService(uint32_t pid, const std::string& name, int64_t time);
    // images: already finished, to know which module each thread starts in. Without it, that stays unknown.
    void finish(const ImageMap* images = nullptr);

    // An id that appears in no event gets an entry of its own, with a made-up name.
    uint32_t processAt(uint32_t pid, int64_t time);
    uint32_t threadAt(uint32_t tid, int64_t time);

    std::vector<Process> processes;
    std::vector<Thread> threads;

private:
    using History = std::unordered_map<uint32_t, std::vector<uint32_t>>;    // id -> indices of its owners, oldest first
    struct Origin { uint32_t pid; int64_t seen; uint64_t start; };

    History processesByPid_, threadsByTid_;
    std::unordered_map<uint32_t, std::string> shortServices_;       // by index, from the command line of the process
    std::vector<Origin> origins_;                   // of each thread, until finish()
    std::unordered_map<uint32_t, uint32_t> hints_;
};
}

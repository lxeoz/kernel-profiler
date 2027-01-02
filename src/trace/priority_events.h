#pragma once
#include "model/priorities.h"
#include "trace/kernel_events.h"

#include <evntcons.h>

namespace kprof
{
struct PriorityChangeEvent
{
    uint32_t pid, tid;
    uint8_t before, now;
};
struct MultimediaEvent
{
    uint32_t tid;
    std::string task;               // only when joining
};

std::optional<PriorityChangeEvent> decodePriorityChange(Payload data);
std::optional<MultimediaEvent> decodeMultimediaJoin(Payload data);
std::optional<MultimediaEvent> decodeMultimediaLeave(Payload data);

constexpr uint16_t kPriorityChangeId = 7;                           // of source::KernelProcess
constexpr uint16_t kMultimediaJoinId = 7, kMultimediaLeaveId = 8;   // of source::Multimedia

// Collects those events; any other is ignored.
class PriorityEvents
{
public:
    // The same as PriorityChange, with the identifiers of Windows.
    struct Change
    {
        int64_t time;
        PriorityChangeEvent event;
        uint32_t cpu;
        // Whose event it is: the thread that the CPU was running. It is the one that made the change, unless a driver interrupted it.
        uint32_t runningPid, runningTid;
    };
    struct Multimedia
    {
        int64_t time;
        MultimediaEvent event;
        bool joined;
    };

    void onEvent(const EVENT_RECORD& record);

    std::vector<Change> changes;
    std::vector<Multimedia> multimedia;
};
}

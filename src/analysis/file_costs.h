#pragma once
#include "model/trace.h"

#include <optional>
#include <stop_token>

namespace kprof
{
// What the disks did for each file. A page fault also causes a read, and its bytes and its time on the disk are counted
// with the reads: the fields about faults only say how many there were and how long the threads waited for them.
struct FileCost
{
    uint32_t file = kNoIndex;               // in Trace::files; kNoIndex puts together everything without a known name
    uint32_t disk = kNoIndex;               // kNoIndex if it is only known from page faults
    bool flush = false;                     // it is about the orders to store everything on a disk, which have no file
    uint64_t readBytes = 0, writtenBytes = 0;
    uint32_t operations = 0;                // reads, writes and flushes
    int64_t time = 0;                       // added up: operations that overlap count in full
    int64_t worst = 0;                      // of any operation or page fault
    uint32_t worstIo = kNoIndex;            // in Schedule::io
    uint32_t faults = 0;
    int64_t faultTime = 0;
    uint32_t calls = 0;                     // to the file system: opening, reading... Most of them never reach a disk
    uint32_t failedCalls = 0;               // such as opening something that does not exist
    int64_t callTime = 0, worstCall = 0;    // includes the time of the disk and of anything in between, such as an antivirus
    uint32_t slowestCall = kNoIndex;        // in Trace::fileCalls
    std::vector<uint32_t> processes;        // the ones that asked for it, most time first
};

struct FileScope
{
    int64_t t0 = INT64_MIN, t1 = INT64_MAX; // operations that overlap it, counted whole
    std::vector<uint32_t> processes;        // empty = all
    std::optional<uint32_t> thread;
};

std::string_view callText(FileCallKind kind);        // "opening", to go before the name of a file
// Most disk time first and, with the same disk time, most time in calls. Empty if a stop is requested.
std::vector<FileCost> fileCosts(const Trace& trace, const FileScope& scope = {}, std::stop_token stop = {});
}

#pragma once
#include "model/schedule.h"

// File calls and memory requests of programs, and when they read the mouse. Times in QPC ticks.
namespace kprof
{
enum class FileCallKind : uint8_t
{
    Open, Read, Write,
    Flush,                          // force what was written to reach the disk
    List,                           // the contents of a folder
    Query,                          // size, dates...
    Change,                         // size, name, dates or deletion
    Control,                        // a command for the file system or a driver
    Close
};

// A call to the file system, from the request to the answer. Most never reach a disk, because the data is already in memory.
// The time includes anything that filters the call, such as an antivirus.
struct FileCall
{
    int64_t t0 = 0, t1 = 0;
    uint32_t thread = kNoIndex;
    uint32_t file = kNoIndex;       // index into Trace::files
    uint32_t bytes = 0;             // requested, in reads and writes
    FileCallKind kind = FileCallKind::Open;
    bool failed = false;            // an error, such as a file that does not exist
};

// A program commits memory, or frees it.
struct MemoryRequest
{
    int64_t time = 0;
    uint64_t address = 0, bytes = 0;
    uint32_t process = 0;           // index into Trace::processes
    uint32_t thread = kNoIndex;
    int32_t stack = -1;             // index into Trace::stacks, leaf to root. None when it is freed
    bool freed = false;
};

// The mouse moved at `read`, and a program picked it up at `seen`.
struct InputReading
{
    int64_t read = 0, seen = 0;
    uint32_t process = 0;           // index into Trace::processes
};
struct Input
{
    bool recorded = false;          // if false, an empty list does not mean that the mouse was still
    int64_t t0 = 0, t1 = 0;         // the stretch that was recorded
    uint32_t lost = 0;              // events that Windows could not deliver
    std::vector<InputReading> readings;     // by seen
};
}

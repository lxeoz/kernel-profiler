#pragma once
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <cstddef>
#include <cstdint>

// How an .etl is laid out on disk, for the code that reads and writes it without going through Windows. It is not documented:
// this is what Windows has written since version 8.
//
// A file is a sequence of buffers of the same size, each with the events of one CPU and a header of its own. The first event of the
// first buffer describes the file: its payload is a TRACE_LOGFILE_HEADER.
namespace kprof::etl
{
struct BufferHeader
{
    static constexpr uint32_t kComplete = 3;            // `state` of a buffer that is no longer being written
    static constexpr uint16_t kCpuInTwoBytes = 0x20;    // `flags`: always set since Windows 8; before, the CPU took one byte
    static constexpr uint16_t kFlags = kCpuInTwoBytes | 1;  // what Windows writes

    uint32_t size;              // of the whole buffer
    uint32_t saved, current;    // in a file, the same as `used`
    int32_t references;
    int64_t time;               // when it was written, by the clock of the events; the first buffer uses another clock
    uint64_t number;            // its position in the file
    uint64_t clock;
    uint16_t cpu, session;
    uint32_t state;
    uint32_t used;              // bytes with data, this header included
    uint16_t flags, type;
    uint64_t unused[2];

    void setUsed(size_t bytes) { used = saved = current = (uint32_t)bytes; }
};
static_assert(sizeof(BufferHeader) == 72 && offsetof(BufferHeader, time) == 16 && offsetof(BufferHeader, cpu) == 40 && offsetof(BufferHeader, used) == 48);

constexpr size_t kFileEventHeader = 32;                 // of the event that describes the file
constexpr size_t kFileHeaderOffset = sizeof(BufferHeader) + kFileEventHeader;
static_assert(sizeof(TRACE_LOGFILE_HEADER) == 280);

constexpr uint8_t kUnusedByte = 0xFF;                   // fills the end of each buffer
constexpr ULONG kRewritten = 0x00010000;                // in LogFileMode: a tool has written the file again, with the buffer count of the original

// Events start at multiples of eight bytes.
constexpr size_t aligned(size_t size) { return (size + 7) & ~size_t{ 7 }; }

// Whether the file has the sizes that this layout expects. The header comes from the file, so nothing else in it can be trusted.
constexpr bool isSupported(const TRACE_LOGFILE_HEADER& header)
{
    return header.BufferSize >= 4096 && header.BufferSize <= (16u << 20) && header.BufferSize % 8 == 0 && header.PointerSize == sizeof(void*);
}

// EVENT_HEADER::HeaderType of a 64-bit event as it is in a file: the mark of every event and the kind of header.
constexpr USHORT kEvent64 = 0xC013;
static_assert(sizeof(EVENT_HEADER) == 80);
}

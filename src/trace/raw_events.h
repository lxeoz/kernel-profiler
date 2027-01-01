#pragma once
#include "base/etl_format.h"

#include <windows.h>
#include <evntcons.h>
#include <cstdint>
#include <optional>
#include <span>

namespace kprof
{
// The buffers and events of an .etl as they are in the file (see base/etl_format.h). Copying events needs this, because Windows
// only gives them already decoded.
struct RawBuffer
{
    std::span<uint8_t> bytes;               // the whole buffer
    uint32_t used = 0;                      // bytes with data, including the header
    int64_t time = 0;                       // when it was written, by the clock of the events; the first buffer uses another clock
    uint16_t cpu = 0, session = 0;
};
// Empty if the header is not valid.
std::optional<RawBuffer> readRawBuffer(std::span<uint8_t> bytes);
// Writes the header of a buffer whose events are already in `bytes`, and fills the unused end. number: its position in the file.
void completeRawBuffer(const RawBuffer& buffer, uint64_t number);

struct RawEvent
{
    std::span<uint8_t> bytes;               // with its header
    std::span<uint8_t> data;                // without it
    int64_t time = 0;
    bool kernel = false;                    // from the kernel itself, with a short header
    bool plain = false;                     // there is nothing unknown between the header and the data
    // In kernel events `hook` has the group and the opcode as they are in the file. `provider` is that of the group, only for those
    // that this program reads, and `id` is the opcode.
    GUID provider{};
    uint16_t hook = 0;
    uint16_t id = 0;
    uint8_t version = 0;
    uint32_t pid = 0;                       // the process that wrote it; 0 in kernel events
    std::span<const uint8_t> schema;        // the description that TraceLogging events carry, without its size
};

// Goes through the events of a buffer. They point to its bytes. An event that is not recognized ends the buffer.
class RawEvents
{
public:
    explicit RawEvents(const RawBuffer& buffer) : rest_(buffer.bytes.subspan(sizeof(etl::BufferHeader), buffer.used - sizeof(etl::BufferHeader))) {}
    std::optional<RawEvent> next();
    bool damaged() const { return damaged_; }       // it ended because of an event that was not recognized

private:
    std::span<uint8_t> rest_;
    bool damaged_ = false;
};

// Writes the size of an event in its header, after changing its length.
void setRawSize(std::span<uint8_t> event, bool kernel);
// The header of an event of this program, which belongs to no process or thread, with `dataSize` bytes after it.
EVENT_HEADER ownEventHeader(const GUID& provider, const EVENT_DESCRIPTOR& kind, int64_t time, size_t dataSize);
}

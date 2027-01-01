#include "trace/raw_events.h"
#include "base/event_sources.h"

#include <algorithm>
#include <cstring>

namespace kprof
{
namespace
{
template <class T> T at(std::span<const uint8_t> bytes, size_t offset)
{
    T value{};
    if (offset + sizeof(T) <= bytes.size()) memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}

// In every event the third byte is the kind of header and the fourth has these marks. The first mark is always there.
constexpr uint8_t kMarks = 0xC0, kEventMark = 0x80;
constexpr size_t kKernelSizeOffset = 4;             // where a kernel event has its size; the others start with it
constexpr uint8_t kProgram32 = 0x12, kProgram64 = 0x13;     // kinds of header of the events of programs

// Length of the header of a kernel event; 0 if it is another kind of event. Each kind has a 32-bit and a 64-bit variant.
size_t kernelHeader(uint8_t type)
{
    switch (type)
    {
    case 1: case 2: return etl::kFileEventHeader;
    case 3: case 4: return 24;                      // without processor times
    case 0x10: case 0x11: return 16;                // and without process and thread
    default: return 0;
    }
}

GUID providerOf(uint8_t group)
{
    switch (group)
    {
    case 0x01: return source::DiskIo;
    case 0x02: return source::PageFault;
    case 0x03: return source::Process;
    case 0x04: return source::FileIo;
    case 0x05: return source::Thread;
    case 0x0F: return source::PerfInfo;
    case 0x14: return source::Image;
    case 0x18: return source::StackWalk;
    default: return {};
    }
}

// Programs can add items to their events, which go before the data. Returns whether all of them are known and safe to copy: others can
// have private data, such as the identifier of the account.
bool readExtensions(RawEvent& event)
{
    std::span<uint8_t>& rest = event.data;
    for (bool more = true; more;)
    {
        constexpr size_t kHead = 8;
        if (rest.size() < kHead) return false;
        const uint16_t type = at<uint16_t>(rest, 2), flags = at<uint16_t>(rest, 4), size = at<uint16_t>(rest, 6);
        more = flags & 1;
        const size_t whole = etl::aligned(kHead + size);
        if (at<uint16_t>(rest, 0) != whole || whole > rest.size()) return false;
        switch (type)
        {
        case EVENT_HEADER_EXT_TYPE_EVENT_SCHEMA_TL:
            event.schema = rest.subspan(kHead, size);
            break;
        case EVENT_HEADER_EXT_TYPE_RELATED_ACTIVITYID:
        case EVENT_HEADER_EXT_TYPE_STACK_TRACE32:
        case EVENT_HEADER_EXT_TYPE_STACK_TRACE64:
        case EVENT_HEADER_EXT_TYPE_EVENT_KEY:
        case EVENT_HEADER_EXT_TYPE_PROV_TRAITS:
        case EVENT_HEADER_EXT_TYPE_PROCESS_START_KEY:
            break;
        default:
            return false;
        }
        rest = rest.subspan(whole);
    }
    return true;
}
}

std::optional<RawBuffer> readRawBuffer(std::span<uint8_t> bytes)
{
    if (bytes.size() < sizeof(etl::BufferHeader)) return {};
    const auto header = at<etl::BufferHeader>(bytes, 0);
    if (header.size != bytes.size() || header.used < sizeof(header) || header.used > bytes.size() || !(header.flags & etl::BufferHeader::kCpuInTwoBytes)) return {};
    return RawBuffer{ bytes, header.used, header.time, header.cpu, header.session };
}

void completeRawBuffer(const RawBuffer& buffer, uint64_t number)
{
    etl::BufferHeader header{};
    header.size = (uint32_t)buffer.bytes.size();
    header.setUsed(buffer.used);
    header.time = buffer.time;
    header.number = number;
    header.cpu = buffer.cpu;
    header.session = buffer.session;
    header.state = etl::BufferHeader::kComplete;
    header.flags = etl::BufferHeader::kFlags;
    memcpy(buffer.bytes.data(), &header, sizeof(header));
    std::ranges::fill(buffer.bytes.subspan(buffer.used), etl::kUnusedByte);
}

std::optional<RawEvent> RawEvents::next()
{
    constexpr size_t kLeast = 16;
    if (rest_.size() < kLeast) return {};
    const uint8_t type = rest_[2], marks = rest_[3];
    RawEvent event;
    const size_t header = kernelHeader(type);
    event.kernel = header != 0;
    size_t size = 0, start = header;
    if (event.kernel)
    {
        size = at<uint16_t>(rest_, kKernelSizeOffset);
        event.id = rest_[6];
        event.hook = at<uint16_t>(rest_, 6);
        event.version = rest_[0];
        event.provider = providerOf(rest_[7]);
        event.time = at<int64_t>(rest_, header == 16 ? 8 : 16);
    }
    else if (type == kProgram32 || type == kProgram64)
    {
        start = sizeof(EVENT_HEADER);
        size = at<uint16_t>(rest_, 0);
        const auto full = at<EVENT_HEADER>(rest_, 0);
        event.id = full.EventDescriptor.Id;
        event.version = full.EventDescriptor.Version;
        event.provider = full.ProviderId;
        event.time = full.TimeStamp.QuadPart;
        event.pid = full.ProcessId;
    }
    if (!(marks & kEventMark) || size < start || size < kLeast || size > rest_.size())
    {
        damaged_ = true;
        rest_ = {};
        return {};
    }
    event.bytes = rest_.first(size);
    event.data = event.bytes.subspan(start);
    event.plain = marks == kMarks;
    if (!event.kernel && (at<uint16_t>(rest_, 4) & EVENT_HEADER_FLAG_EXTENDED_INFO)) event.plain &= readExtensions(event);
    rest_ = rest_.subspan(std::min(etl::aligned(size), rest_.size()));
    return event;
}

void setRawSize(std::span<uint8_t> event, bool kernel)
{
    const auto size = (uint16_t)event.size();
    memcpy(event.data() + (kernel ? kKernelSizeOffset : 0), &size, sizeof(size));
}

EVENT_HEADER ownEventHeader(const GUID& provider, const EVENT_DESCRIPTOR& kind, int64_t time, size_t dataSize)
{
    EVENT_HEADER header{};
    header.Size = (USHORT)(sizeof(header) + dataSize);
    header.HeaderType = etl::kEvent64;
    header.Flags = EVENT_HEADER_FLAG_64_BIT_HEADER | EVENT_HEADER_FLAG_NO_CPUTIME;
    header.ThreadId = header.ProcessId = UINT32_MAX;
    header.TimeStamp.QuadPart = time;
    header.ProviderId = provider;
    header.EventDescriptor = kind;
    return header;
}
}

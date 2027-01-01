#include "trace/graphics_state.h"
#include "base/event_sources.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace kprof
{
namespace
{
constexpr USHORT kObject = 1;
constexpr uint16_t kKnown[] = { 27, 29, 30, 32, 110, 250, 422, 424 };      // they describe objects, never work or frames
struct Header { uint16_t id; uint8_t version, zero; uint32_t pid; };
}

std::optional<EVENT_RECORD> decodeGraphicsState(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    Header inside;
    if (header.ProviderId != source::OwnGraphics || header.EventDescriptor.Id != kObject || record.UserDataLength < sizeof(inside)) return {};
    memcpy(&inside, record.UserData, sizeof(inside));
    if (!std::ranges::contains(kKnown, inside.id)) return {};
    EVENT_RECORD out = record;
    out.EventHeader.ProviderId = source::DxgKrnl;
    out.EventHeader.EventDescriptor.Id = inside.id;
    out.EventHeader.EventDescriptor.Version = inside.version;
    out.EventHeader.ProcessId = inside.pid;
    out.UserData = static_cast<uint8_t*>(record.UserData) + sizeof(inside);
    out.UserDataLength = (USHORT)(record.UserDataLength - sizeof(inside));
    return out;
}
}

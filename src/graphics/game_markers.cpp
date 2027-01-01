#include "graphics/game_markers.h"
#include "base/event_sources.h"

#include <cstring>
#include <span>
#include <string_view>

namespace kprof
{
namespace
{
// Reads the description that a TraceLogging event carries: its name, and the name and type of each field.
class Schema
{
public:
    explicit Schema(const EVENT_RECORD& record)
    {
        for (USHORT i = 0; record.ExtendedData && i < record.ExtendedDataCount; ++i)
        {
            const EVENT_HEADER_EXTENDED_DATA_ITEM& item = record.ExtendedData[i];
            if (item.ExtType != EVENT_HEADER_EXT_TYPE_EVENT_SCHEMA_TL || !item.DataPtr) continue;
            rest_ = { reinterpret_cast<const uint8_t*>((uintptr_t)item.DataPtr), item.DataSize };
            byte(), byte();                     // size of the description
            while (byte() & 0x80) {}            // tags
            break;
        }
    }

    std::string_view text()
    {
        const auto* begin = reinterpret_cast<const char*>(rest_.data());
        const void* end = rest_.empty() ? nullptr : memchr(begin, 0, rest_.size());
        if (!end) return rest_ = {}, std::string_view();
        std::string_view value(begin, static_cast<const char*>(end) - begin);
        rest_ = rest_.subspan(value.size() + 1);
        return value;
    }

    // Whether the next field has that name and type.
    bool field(std::string_view name, uint8_t type)
    {
        if (text() != name) return false;
        uint8_t found = byte();
        if ((found & 0x7F) != type) return false;
        if (found & 0x80)
            for (uint8_t more = byte(); more & 0x80;) more = byte();    // output format and tags
        return true;
    }

private:
    uint8_t byte()
    {
        if (rest_.empty()) return 0;
        uint8_t value = rest_.front();
        rest_ = rest_.subspan(1);
        return value;
    }

    std::span<const uint8_t> rest_;
};
}

std::optional<GameMarker> decodeGameMarker(const EVENT_RECORD& record)
{
    if (!IsEqualGUID(record.EventHeader.ProviderId, source::GameMarkers)) return {};
    constexpr uint8_t kUint32 = 8, kUint64 = 10;            // TlgInUINT32 and TlgInUINT64
#pragma pack(push, 1)
    struct { uint32_t marker; uint64_t frame; } data;
#pragma pack(pop)
    if (record.UserDataLength < sizeof data) return {};
    Schema schema(record);
    const std::string_view name = schema.text();
    // Later versions of the event add fields at the end and a number to its name.
    if ((!name.starts_with("PCLStatsEvent") && !name.starts_with("ReflexStatsEvent")) || !schema.field("Marker", kUint32) || !schema.field("FrameID", kUint64)) return {};
    memcpy(&data, record.UserData, sizeof data);
    if (data.marker >= (uint32_t)GameStep::Count) return {};        // other markers, such as those of input
    return GameMarker{ record.EventHeader.TimeStamp.QuadPart, record.EventHeader.ProcessId, data.frame, (GameStep)data.marker };
}
}

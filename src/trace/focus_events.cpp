#include "trace/focus_events.h"
#include "trace/payload_reader.h"

namespace kprof
{
std::optional<FocusEvent> decodeFocusChange(Payload data, int64_t time)
{
    Reader in(data);
    in.skip(4);                     // the session of Windows
    FocusEvent event{ .time = time };
    event.before = in.get<uint32_t>();
    event.now = in.get<uint32_t>();
    if (!in.ok() || event.before == event.now) return std::nullopt;
    return event;
}
}

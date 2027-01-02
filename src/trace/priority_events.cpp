#include "trace/priority_events.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "trace/clean_text.h"
#include "trace/payload_reader.h"

namespace kprof
{
namespace
{
constexpr uint8_t kHighest = 31;
constexpr size_t kMaxTask = 64;
}

std::optional<PriorityChangeEvent> decodePriorityChange(Payload data)
{
    Reader in(data);
    PriorityChangeEvent event{};
    event.pid = in.get<uint32_t>();
    event.tid = in.get<uint32_t>();
    event.before = in.get<uint8_t>();
    event.now = in.get<uint8_t>();
    if (!in.ok() || !event.tid || event.before > kHighest || event.now > kHighest) return std::nullopt;
    return event;
}

std::optional<MultimediaEvent> decodeMultimediaJoin(Payload data)
{
    Reader in(data);
    MultimediaEvent event{};
    event.tid = in.get<uint32_t>();
    in.skip(3);                                 // the priorities that it can have
    if (!in.ok() || !event.tid) return std::nullopt;
    event.task = cleanText(narrow(in.wide()), kMaxTask);
    return event;
}

std::optional<MultimediaEvent> decodeMultimediaLeave(Payload data)
{
    Reader in(data);
    MultimediaEvent event{};
    event.tid = in.get<uint32_t>();
    if (!in.ok() || !event.tid) return std::nullopt;
    return event;
}

void PriorityEvents::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const Payload data{ static_cast<const uint8_t*>(record.UserData), record.UserDataLength };
    const int64_t time = header.TimeStamp.QuadPart;
    const USHORT id = header.EventDescriptor.Id;
    if (header.ProviderId == source::KernelProcess && id == kPriorityChangeId)
    {
        if (const auto event = decodePriorityChange(data)) changes.push_back({ time, *event, GetEventProcessorIndex(&record), header.ProcessId, header.ThreadId });
    }
    else if (header.ProviderId == source::Multimedia && (id == kMultimediaJoinId || id == kMultimediaLeaveId))
    {
        const bool joined = id == kMultimediaJoinId;
        if (auto event = joined ? decodeMultimediaJoin(data) : decodeMultimediaLeave(data)) multimedia.push_back({ time, std::move(*event), joined });
    }
}
}

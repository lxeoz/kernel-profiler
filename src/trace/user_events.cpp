#include "trace/user_events.h"
#include "base/event_sources.h"
#include "trace/payload_reader.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr USHORT kOnlyEvent = 1;        // each of the two providers has a single event
}

std::optional<InputBatch> decodeInputBatch(Payload data)
{
    Reader in(data);
    InputBatch batch;
    batch.from = in.get<int64_t>();
    batch.until = in.get<int64_t>();
    batch.lost = in.get<uint32_t>();
    const uint32_t count = in.get<uint32_t>();
    constexpr size_t kSliceBytes = 24;
    if (!in.ok() || batch.from <= 0 || batch.until < batch.from || in.left() / kSliceBytes < count) return std::nullopt;
    batch.readings.reserve(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        InputReading reading;
        reading.read = in.get<int64_t>();
        reading.seen = in.get<int64_t>();
        reading.process = in.get<uint32_t>();
        in.skip(4);
        if (reading.read > 0 && reading.read <= reading.seen && reading.seen >= batch.from && reading.seen <= batch.until) batch.readings.push_back(reading);
    }
    return batch;
}

void UserEvents::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    if (header.EventDescriptor.Id != kOnlyEvent || header.EventDescriptor.Version != 0) return;
    if (header.ProviderId == source::OwnMarks) return marks_.push_back(header.TimeStamp.QuadPart);
    if (header.ProviderId != source::OwnInput) return;
    const auto batch = decodeInputBatch({ static_cast<const uint8_t*>(record.UserData), record.UserDataLength });
    // The event is written after the readings it describes.
    if (!batch || batch->until > header.TimeStamp.QuadPart) return;
    input_.t0 = input_.recorded ? std::min(input_.t0, batch->from) : batch->from;
    input_.t1 = std::max(input_.t1, batch->until);
    input_.recorded = true;
    input_.lost = std::max(input_.lost, batch->lost);
    input_.readings.append_range(batch->readings);
}

Input UserEvents::takeInput(int64_t begin)
{
    input_.t0 = std::max(input_.t0, begin);
    input_.t1 = std::max(input_.t1, input_.t0);
    std::erase_if(input_.readings, [&](const InputReading& r) { return r.seen < begin; });
    std::ranges::stable_sort(input_.readings, {}, &InputReading::seen);
    return std::move(input_);
}

std::vector<int64_t> UserEvents::takeMarks(int64_t begin)
{
    std::erase_if(marks_, [&](int64_t time) { return time < begin; });
    std::ranges::sort(marks_);
    return std::move(marks_);
}
}

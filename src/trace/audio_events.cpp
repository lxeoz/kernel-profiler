#include "trace/audio_events.h"
#include "base/event_sources.h"
#include "trace/payload_reader.h"

#include <algorithm>
#include <utility>

namespace kprof
{
namespace
{
constexpr USHORT kStarved = 33, kDeviceStarved = 44, kServed = 160;
// A stream that is not served for this long has stopped: what comes later is another sound, even at the same address.
constexpr int64_t kStoppedMs = 100;
constexpr int64_t kSamePassMs = 5;          // one pass over all the streams takes much less
}

std::optional<StarvedStream> decodeStarvedStream(Payload data)
{
    Reader in(data);
    StarvedStream event{};
    event.stream = in.get<uint64_t>();
    in.skip(4 + 4);                                 // positions of the program and of the mixer in the buffer
    event.size = in.get<uint32_t>();
    // Windows calls it "bytes available", but it holds the bytes that were asked for and were missing.
    event.missing = in.get<uint32_t>();
    if (!in.ok() || !event.stream || !event.missing || event.missing > event.size) return std::nullopt;
    return event;
}

std::optional<ServedStream> decodeServedStream(Payload data)
{
    Reader in(data);
    ServedStream event{};
    event.stream = in.get<uint64_t>();
    event.pid = in.get<uint32_t>();
    in.skip(8);                                     // an event handle of the program
    return in.ok() && event.stream ? std::optional(event) : std::nullopt;
}

bool isDeviceStarved(Payload data)
{
    Reader in(data);
    in.skip(8);
    // How far the device has read, and how far there was sound written.
    const uint64_t read = in.get<uint64_t>();
    in.skip(8);
    const uint64_t written = in.get<uint64_t>();
    in.skip(8);
    return in.ok() && read > written;
}

void AudioEvents::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    if (header.ProviderId != source::Audio || header.EventDescriptor.Version != 0) return;
    const Payload data{ static_cast<const uint8_t*>(record.UserData), record.UserDataLength };
    const int64_t time = header.TimeStamp.QuadPart;
    switch (header.EventDescriptor.Id)
    {
    case kStarved:
        // It comes just before kServed for the same stream, which says whose stream it is.
        if (const auto event = decodeStarvedStream(data)) streams_[event->stream].starved = true;
        break;
    case kServed:
        if (const auto event = decodeServedStream(data)) onServed(*event, pumps_[header.ThreadId], time);
        break;
    case kDeviceStarved:
        if (isDeviceStarved(data)) onDeviceStarved(pumps_[header.ThreadId], time);
        break;
    default:
        break;
    }
}

void AudioEvents::onServed(const ServedStream& served, Pump& pump, int64_t time)
{
    Stream& stream = streams_[served.stream];
    const bool starved = std::exchange(stream.starved, false);
    if (pump.lateSeen)
    {
        // The device keeps running for a while when nobody plays. The cut was only heard if the same stream was there before and after.
        const bool heard = stream.last >= pump.lateSince - ms(kSamePassMs) && stream.last <= pump.lateSince && time - pump.lateSeen <= ms(kStoppedMs);
        if (heard) audio_.gaps.push_back({ .t0 = pump.lateSince, .t1 = pump.lateSeen, .process = 0, .kind = AudioGapKind::MixerLate });
        if (heard || time - pump.lateSeen > ms(kSamePassMs)) pump.lateSince = pump.lateSeen = 0;
    }
    pump.last = time;

    if (stream.since && (stream.pid != served.pid || time < stream.last || time - stream.last > ms(kStoppedMs)))
    {
        close(stream);
        stream = {};
    }
    if (!stream.since) stream.since = time, stream.pid = served.pid;
    stream.last = time;
    if (starved)
    {
        if (stream.fed && !std::exchange(stream.timesEmpty, stream.timesEmpty + 1)) stream.emptySince = time;
        return;
    }
    if (stream.timesEmpty) audio_.gaps.push_back({ .t0 = stream.emptySince, .t1 = time, .process = stream.pid, .single = stream.timesEmpty == 1 });
    stream.timesEmpty = 0;
    stream.fed = true;
}

void AudioEvents::onDeviceStarved(Pump& pump, int64_t time)
{
    if (!pump.last || time < pump.last) return;
    if (!pump.lateSeen) pump.lateSince = pump.last;
    pump.lateSeen = time;
}

void AudioEvents::close(const Stream& stream)
{
    if (stream.last > stream.since) audio_.streams.push_back({ stream.since, stream.last, stream.pid });
}

Audio AudioEvents::take(int64_t begin)
{
    for (const auto& [id, stream] : streams_) close(stream);
    streams_.clear();
    pumps_.clear();
    std::erase_if(audio_.streams, [&](const AudioStream& s) { return s.t1 <= begin; });
    std::erase_if(audio_.gaps, [&](const AudioGap& g) { return g.t0 < begin; });
    for (AudioStream& stream : audio_.streams) stream.t0 = std::max(stream.t0, begin);
    std::ranges::stable_sort(audio_.streams, {}, &AudioStream::t0);
    std::ranges::stable_sort(audio_.gaps, {}, &AudioGap::t0);
    return std::move(audio_);
}
}

#include "trace/network_events.h"
#include "base/event_sources.h"
#include "trace/payload_reader.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr USHORT kBatch = 1;
constexpr uint8_t kDirection = 3, kUdp = 4, kLocal = 8;
}

std::optional<NetworkBatch> decodeNetworkBatch(Payload data)
{
    Reader in(data);
    NetworkBatch batch;
    batch.from = in.get<int64_t>();
    batch.until = in.get<int64_t>();
    batch.lost = in.get<uint32_t>();
    const uint32_t count = in.get<uint32_t>();
    constexpr size_t kSliceBytes = 24;
    if (!in.ok() || batch.from <= 0 || batch.until < batch.from || in.left() / kSliceBytes < count) return std::nullopt;
    batch.traffic.reserve(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        NetworkTraffic traffic;
        traffic.time = in.get<int64_t>();
        traffic.process = in.get<uint32_t>();
        traffic.packets = in.get<uint32_t>();
        traffic.bytes = in.get<uint32_t>();
        const uint8_t kind = in.get<uint8_t>();
        in.skip(3);
        if (traffic.time < batch.from || traffic.time > batch.until || !traffic.packets || (kind & kDirection) > (uint8_t)NetworkDirection::Resent) continue;
        traffic.direction = (NetworkDirection)(kind & kDirection);
        traffic.udp = kind & kUdp;
        traffic.local = kind & kLocal;
        batch.traffic.push_back(traffic);
    }
    return batch;
}

void NetworkEvents::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    if (header.ProviderId != source::OwnNetwork || header.EventDescriptor.Id != kBatch || header.EventDescriptor.Version != 0) return;
    const auto batch = decodeNetworkBatch({ static_cast<const uint8_t*>(record.UserData), record.UserDataLength });
    // The event is written after the traffic it describes.
    if (!batch || batch->until > header.TimeStamp.QuadPart) return;
    network_.t0 = network_.recorded ? std::min(network_.t0, batch->from) : batch->from;
    network_.t1 = std::max(network_.t1, batch->until);
    network_.recorded = true;
    network_.lost = std::max(network_.lost, batch->lost);
    network_.traffic.append_range(batch->traffic);
}

Network NetworkEvents::take(int64_t begin)
{
    network_.t0 = std::max(network_.t0, begin);
    network_.t1 = std::max(network_.t1, network_.t0);
    std::erase_if(network_.traffic, [&](const NetworkTraffic& t) { return t.time < begin; });
    std::ranges::stable_sort(network_.traffic, {}, &NetworkTraffic::time);
    return std::move(network_);
}
}

#include "capture/network_meter.h"
#include "base/clock.h"
#include "base/event_sources.h"
#include "capture/session_names.h"

#include <evntprov.h>
#include <algorithm>

namespace kprof
{
namespace
{
constexpr USHORT kTransferEvents[] = { 10, 11, 14, 26, 27, 30, 42, 43, 58, 59 };     // decodeTransfer says what each one is
constexpr EventProvider kProvider{ L"Kernel-Network", source::KernelNetwork, TRACE_LEVEL_INFORMATION, 0x30, kTransferEvents };
}

const EventProvider& networkProvider() { return kProvider; }

NetworkMeter::NetworkMeter() : PrivateListener(kNetworkSessionName, source::OwnNetwork), slices_(ticksPerSecond()) {}

Result<std::unique_ptr<NetworkMeter>> NetworkMeter::start(TRACEHANDLE recording)
{
    std::unique_ptr<NetworkMeter> meter(new NetworkMeter);
    if (auto opened = meter->open(recording, kProvider); !opened) return std::unexpected(opened.error());
    return meter;
}

void NetworkMeter::hear(const EVENT_RECORD& record)
{
    if (const auto transfer = decodeTransfer(record.EventHeader, { static_cast<const uint8_t*>(record.UserData), record.UserDataLength })) slices_.add(*transfer);
}

void NetworkMeter::write(int64_t until)
{
    std::vector<NetworkSlice> slices;
    try { slices = slices_.take(); }
    catch (const std::exception&) { lost_.addOwn(); }
    std::span<NetworkSlice> left(slices);
    until = std::max(until, written_);
    do
    {
        const auto part = left.first(std::min(left.size(), kSlicesPerBatch));
        left = left.subspan(part.size());
        // The time that a batch covers ends where that of the next one starts.
        const int64_t end = left.empty() ? until : std::clamp(left.front().time, written_, until);
        NetworkBatchHeader header{ written_, end, lost_.total(), (uint32_t)part.size() };
        // The events of another CPU can arrive a moment late.
        for (const NetworkSlice& slice : part) header.from = std::min(header.from, slice.time), header.until = std::max(header.until, slice.time);
        EVENT_DATA_DESCRIPTOR data[2];
        EventDataDescCreate(&data[0], &header, sizeof(header));
        EventDataDescCreate(&data[1], part.data(), (ULONG)part.size_bytes());
        send(std::span(data).first(part.empty() ? 1 : 2));
        written_ = end;
    } while (!left.empty());
}
}

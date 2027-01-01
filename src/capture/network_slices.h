#pragma once
#include <windows.h>
#include <evntcons.h>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// What is kept about the network traffic: which program, when, how much and in which direction. Windows also
// says with whom, but neither the addresses nor the ports get past decodeTransfer.
namespace kprof
{
struct NetworkSlice
{
    enum Kind : uint8_t { Received = 0, Sent = 1, Resent = 2, Udp = 4, Local = 8 };     // one of the first three, plus any of the other two

    int64_t time = 0;               // QPC of the first packet
    uint32_t pid = 0;
    uint32_t packets = 0;
    uint32_t bytes = 0;
    uint8_t kind = 0;
    uint8_t zero[3]{};
};
static_assert(sizeof(NetworkSlice) == 24);      // as it is written in the capture

// A single transfer. Empty if the event is another one, is damaged or tells of no data.
std::optional<NetworkSlice> decodeTransfer(const EVENT_HEADER& header, std::span<const uint8_t> data);

// Adds up transfers of the same program and kind that are less than a millisecond apart: a download has thousands per second.
class NetworkSlices
{
public:
    explicit NetworkSlices(int64_t frequency) : millisecond_(frequency / 1000) {}
    void add(const NetworkSlice& transfer);     // in time order
    std::vector<NetworkSlice> take();

private:
    int64_t millisecond_;
    std::vector<NetworkSlice> slices_;
};

// Starts each batch in the capture; its slices follow. Everything between `from` and `until` was heard:
// without slices, there was no traffic.
struct NetworkBatchHeader
{
    int64_t from = 0, until = 0;
    uint32_t lost = 0;              // events that Windows could not deliver, since the start
    uint32_t count = 0;
};
static_assert(sizeof(NetworkBatchHeader) == 24);
constexpr size_t kSlicesPerBatch = 2000;        // an event cannot be longer than 64 KB
}

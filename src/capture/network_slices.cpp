#include "capture/network_slices.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace kprof
{
namespace
{
struct Transfer
{
    USHORT id;
    uint8_t kind;
    uint8_t addressBytes;
};
constexpr Transfer kTransfers[] = {
    { 10, NetworkSlice::Sent, 4 }, { 11, NetworkSlice::Received, 4 }, { 14, NetworkSlice::Resent, 4 },
    { 26, NetworkSlice::Sent, 16 }, { 27, NetworkSlice::Received, 16 }, { 30, NetworkSlice::Resent, 16 },
    { 42, NetworkSlice::Sent | NetworkSlice::Udp, 4 }, { 43, NetworkSlice::Received | NetworkSlice::Udp, 4 },
    { 58, NetworkSlice::Sent | NetworkSlice::Udp, 16 }, { 59, NetworkSlice::Received | NetworkSlice::Udp, 16 } };

// 127.x.x.x, ::1 and ::ffff:127.x.x.x.
bool isLoopback(std::span<const uint8_t> address)
{
    if (address.size() == 4) return address[0] == 127;
    constexpr uint8_t kSelf[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 }, kMapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    return !memcmp(address.data(), kSelf, sizeof(kSelf)) || (!memcmp(address.data(), kMapped, sizeof(kMapped)) && address[12] == 127);
}
}

std::optional<NetworkSlice> decodeTransfer(const EVENT_HEADER& header, std::span<const uint8_t> data)
{
    const auto transfer = std::ranges::find(kTransfers, header.EventDescriptor.Id, &Transfer::id);
    constexpr size_t kAddresses = 8;            // they come after the process and the size
    if (transfer == std::end(kTransfers) || header.EventDescriptor.Version != 0 || data.size() < kAddresses + 2 * (size_t)transfer->addressBytes) return std::nullopt;
    NetworkSlice slice{ .time = header.TimeStamp.QuadPart, .packets = 1, .kind = transfer->kind };
    memcpy(&slice.pid, data.data(), sizeof(slice.pid));
    memcpy(&slice.bytes, data.data() + 4, sizeof(slice.bytes));
    // The end of a TCP connection is logged as zero bytes received. An empty UDP packet is still a packet.
    if (!slice.bytes && !(slice.kind & NetworkSlice::Udp)) return std::nullopt;
    const auto remote = data.subspan(kAddresses, transfer->addressBytes), local = data.subspan(kAddresses + transfer->addressBytes, transfer->addressBytes);
    // A program can also reach another one on the same PC through the address of the PC in the network.
    if (std::ranges::equal(remote, local) || isLoopback(remote) || isLoopback(local)) slice.kind |= NetworkSlice::Local;
    return slice;
}

void NetworkSlices::add(const NetworkSlice& transfer)
{
    constexpr size_t kLooked = 16;              // how many recent slices to check; with more programs at once there would just be more slices
    for (size_t i = slices_.size(), looked = 0; i-- > 0 && looked < kLooked; ++looked)
    {
        NetworkSlice& slice = slices_[i];
        if (transfer.time < slice.time || transfer.time - slice.time >= millisecond_) break;
        if (slice.pid != transfer.pid || slice.kind != transfer.kind || slice.bytes > UINT32_MAX - transfer.bytes) continue;
        slice.bytes += transfer.bytes;
        slice.packets += transfer.packets;
        return;
    }
    slices_.push_back(transfer);
}

std::vector<NetworkSlice> NetworkSlices::take() { return std::exchange(slices_, {}); }
}

#pragma once
#include <cstdint>
#include <vector>

// How much each program sent and received. Contents and addresses are never recorded.
namespace kprof
{
enum class NetworkDirection : uint8_t
{
    Received,
    Sent,
    Resent                          // TCP sent it again because the other side had not confirmed it in time
};

// What a program moved in one direction within a millisecond.
struct NetworkTraffic
{
    int64_t time = 0;               // QPC ticks, of its first packet
    uint32_t process = 0;           // index into Trace::processes
    uint32_t packets = 0;           // as Windows counts them. In a large transfer, one can cover several packets on the wire
    uint32_t bytes = 0;             // without the network headers
    NetworkDirection direction = NetworkDirection::Received;
    bool udp = false;               // otherwise TCP
    bool local = false;             // between programs of this PC, without using the network
};

struct Network
{
    bool recorded = false;          // if false, an empty list does not mean that there was no traffic
    int64_t t0 = 0, t1 = 0;         // the stretch that was recorded. Traffic outside of it is unknown
    uint32_t lost = 0;              // events that Windows could not deliver. If any, there was more traffic than this
    std::vector<NetworkTraffic> traffic;    // by time
};
}

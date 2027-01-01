#pragma once
#include "model/trace.h"

#include <stop_token>
#include <string>
#include <vector>

// Who used the network, how much and when.
namespace kprof
{
struct NetworkScope
{
    int64_t t0 = INT64_MIN, t1 = INT64_MAX;
    std::vector<uint32_t> processes;        // indices in Trace::processes; empty = all
    bool local = false;                     // traffic between programs of this PC, instead of what goes through the network
};

struct NetworkAmount
{
    // packets is only for UDP: Windows reports TCP data in pieces that are not the packets of the network.
    uint64_t bytes = 0, packets = 0;
    NetworkAmount& operator+=(const NetworkAmount& other) { bytes += other.bytes; packets += other.packets; return *this; }
};

struct ProgramTraffic
{
    uint32_t process = kNoIndex;            // kNoIndex in a total
    NetworkAmount tcpReceived, tcpSent, udpReceived, udpSent;
    NetworkAmount resent;                   // TCP that had to be sent again; not in tcpSent
    double fastestReceived = 0, fastestSent = 0;    // bytes per second, in its busiest second

    NetworkAmount received() const { return NetworkAmount(tcpReceived) += udpReceived; }
    NetworkAmount sent() const { return NetworkAmount(tcpSent) += udpSent; }
    uint64_t bytes() const { return received().bytes + sent().bytes; }
};
// For how long the network was being recorded within the scope, to calculate averages.
double networkSeconds(const Trace& trace, const NetworkScope& scope);
// The ones with most traffic first. If a stop is requested the result is incomplete.
std::vector<ProgramTraffic> trafficByProgram(const Trace& trace, const NetworkScope& scope, std::stop_token stop = {});
ProgramTraffic trafficOf(const Trace& trace, const NetworkScope& scope);        // the total

struct TrafficPoint
{
    NetworkAmount received, sent;
};
// The traffic in each of `points` equal parts of the scope, which must have both ends.
std::vector<TrafficPoint> trafficOverTime(const Trace& trace, const NetworkScope& scope, size_t points);

// A stretch of data arriving from the network, with less than a tenth of a second between arrivals.
struct TrafficBurst
{
    int64_t t0 = 0, t1 = 0;
    uint64_t bytes = 0;
    uint32_t process = kNoIndex;            // the one that received most
};
std::vector<TrafficBurst> receivedBy(const Trace& trace, uint32_t process);
std::vector<TrafficBurst> receivedByOthers(const Trace& trace, uint32_t process);      // by all the programs except that one

// A stretch in which nothing arrived for a program that was getting UDP packets at a steady pace, as online games do.
// It can be what players call lag, whoever is to blame for it. The ping cannot be measured from a capture.
struct NetworkGap
{
    int64_t t0 = 0, t1 = 0;                 // the last packet before and the first one after
    int64_t usual = 0;                      // median time between packets in the two seconds before
    uint32_t sentMeanwhile = 0;             // packets, without what may have been the answer to the last one received
    uint64_t othersReceived = 0;            // bytes that other programs received: if there are any, the connection was not down
};
struct IncomingPace
{
    bool steady = false;                    // packets arrived often and evenly enough to notice a gap
    double packetsPerSecond = 0;            // UDP, over the whole capture
    std::vector<NetworkGap> gaps;           // by time
    bool incomplete = false;                // part of the traffic was not recorded, which would look like gaps, so none are looked for
};
IncomingPace incomingPace(const Trace& trace, uint32_t process, bool local = false);

std::string rateText(double bytesPerSecond);    // "38.2 MB/s"
}

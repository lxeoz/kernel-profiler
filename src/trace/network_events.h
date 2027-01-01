#pragma once
#include "model/network.h"
#include "trace/kernel_events.h"

#include <evntcons.h>

namespace kprof
{
struct NetworkBatch
{
    int64_t from = 0, until = 0;
    uint32_t lost = 0;
    std::vector<NetworkTraffic> traffic;        // `process` holds the PID
};
// The traffic totals that a recording writes, see capture/network_slices.h. Entries that make no sense are left out.
std::optional<NetworkBatch> decodeNetworkBatch(Payload data);

// Collects those events; any other is ignored. Processes are left as PIDs.
class NetworkEvents
{
public:
    void onEvent(const EVENT_RECORD& record);
    // Leaves out what is before `begin`, where a circular capture is incomplete.
    Network take(int64_t begin);

private:
    Network network_;
};
}

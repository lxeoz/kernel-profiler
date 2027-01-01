#pragma once
#include "capture/network_slices.h"
#include "capture/private_listener.h"

#include <memory>

namespace kprof
{
// The only network events that are ever listened to: some bytes were sent, received or sent again. None of them
// carries the contents.
const EventProvider& networkProvider();

// Writes into a recording how much traffic each program has. The events of Windows include the remote address, so they
// do not go to the recording: only this program receives them, adds them up by program and millisecond, and writes the
// totals.
class NetworkMeter final : public PrivateListener
{
public:
    static Result<std::unique_ptr<NetworkMeter>> start(TRACEHANDLE recording);
    ~NetworkMeter() { close(); }                // writes what was left

private:
    NetworkMeter();
    void hear(const EVENT_RECORD& record) override;
    void write(int64_t until) override;

    NetworkSlices slices_;
};
}

#pragma once
#include "base/error.h"
#include "capture/gpu_record.h"

#include <windows.h>
#include <evntrace.h>
#include <evntprov.h>
#include <memory>
#include <stop_token>
#include <thread>
#include <vector>

namespace kprof
{
// Writes into a recording the clocks and the power of each graphics card. Windows does not log them, so a thread asks for
// them twice a second.
class GpuMeter
{
public:
    // Opens the cards. Call it before the recording starts, so that it does not show there. nullptr if no card tells its clock.
    static std::unique_ptr<GpuMeter> prepare();
    Result<void> start(TRACEHANDLE recording);
    ~GpuMeter();
    GpuMeter(const GpuMeter&) = delete;
    GpuMeter& operator=(const GpuMeter&) = delete;

private:
    struct Card
    {
        uint32_t handle = 0;                    // a D3DKMT_HANDLE
        uint32_t engine = 0;                    // the one that draws: its clock is taken as that of the card
        uint64_t adapter = 0;                   // its LUID
        int64_t asked = 0;                      // when it was last asked
        int turn = 0;                           // counts the queries: only some of them ask for everything
        GpuRecord last;
    };
    GpuMeter() = default;
    void run(std::stop_token stop);
    void read(Card& card);

    std::vector<Card> cards_;
    REGHANDLE writer_ = 0;
    std::jthread thread_;
};
}

#pragma once
#include <atomic>
#include <cstdint>

namespace kprof
{
// Counts the events that were missed: those that Windows lost, which it tells as a total since the start, and those that it
// delivered but this program could not keep. One thread receives events while others ask for the total.
class LostEvents
{
public:
    void told(uint32_t total) { byWindows_ = total; }
    void addOwn() { ++own_; }
    uint32_t total() const { return byWindows_ + own_; }

private:
    std::atomic<uint32_t> byWindows_ = 0, own_ = 0;
};
}

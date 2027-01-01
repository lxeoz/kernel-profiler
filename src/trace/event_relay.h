#pragma once
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace kprof
{
// Handles events in another thread, in the same order. Windows reads a file in a single thread and
// takes about as long to decode it as this program takes to interpret it.
//
// An event is only valid during its callback, so what travels is a copy of it with everything it
// points to. The number of blocks is fixed: a reader that gets ahead waits instead of filling the memory.
class EventRelay
{
public:
    explicit EventRelay(std::function<void(EVENT_RECORD&)> handler);
    ~EventRelay();                              // drops what has not been handled yet

    // Both rethrow what the handler threw. After that nothing else is handled.
    void post(const EVENT_RECORD& record);
    void finish();                              // returns when everything has been handled

private:
    // Any event fits in an empty block: its data and each of its extended items are under 64 KB.
    struct Block
    {
        std::vector<std::byte> bytes;
        size_t used = 0;
        std::vector<EVENT_RECORD*> events;      // inside bytes
    };

    static size_t sizeOf(const EVENT_RECORD& record);
    static void copy(const EVENT_RECORD& record, Block& block);
    void send();
    void run();

    std::function<void(EVENT_RECORD&)> handler_;
    std::unique_ptr<Block> filling_;            // only used by the thread that posts
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::unique_ptr<Block>> full_, empty_;
    bool busy_ = false, leaving_ = false;
    std::exception_ptr failure_;
    std::jthread thread_;                       // last: it uses the rest
};
}

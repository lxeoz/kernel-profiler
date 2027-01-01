#pragma once
#include "model/audio.h"
#include "trace/kernel_events.h"

#include <evntcons.h>
#include <map>
#include <optional>

namespace kprof
{
struct StarvedStream
{
    uint64_t stream;                // an address, only good to tell streams apart
    uint32_t missing, size;         // bytes that were not there in time, and bytes of the whole buffer
};
struct ServedStream
{
    uint64_t stream;
    uint32_t pid;                   // 0 if the program did not ask to be notified
};
std::optional<StarvedStream> decodeStarvedStream(Payload data);
std::optional<ServedStream> decodeServedStream(Payload data);
bool isDeviceStarved(Payload data);

// Finds out when the sound was cut, from what the Windows mixer (audiodg.exe) logs on each pass over the streams, usually every
// 10 ms. A stream that ends also runs out of data: it only counts as a cut if more data came afterwards.
class AudioEvents
{
public:
    explicit AudioEvents(int64_t frequency) : frequency_(frequency) {}
    void onEvent(const EVENT_RECORD& record);
    // Leaves out what is before `begin`, where a circular capture is incomplete. Processes are given as PIDs, 0 if unknown.
    Audio take(int64_t begin);

private:
    struct Stream
    {
        int64_t since = 0, last = 0;        // first and last time it was served
        uint32_t pid = 0;
        bool fed = false;                   // it has had data at least once: until then there is nothing to cut
        bool starved = false;               // it has run out of data since it was last served
        int64_t emptySince = 0;             // meaningless if timesEmpty is 0
        uint32_t timesEmpty = 0;            // in a row
    };
    // A thread of the mixer: there is one per device.
    struct Pump
    {
        int64_t last = 0;                   // when it last served a stream
        // If the device itself ran out of sound: when the thread had last run, and when it noticed. 0 = it did not.
        int64_t lateSince = 0, lateSeen = 0;
    };
    void onServed(const ServedStream& served, Pump& pump, int64_t time);
    void onDeviceStarved(Pump& pump, int64_t time);
    void close(const Stream& stream);
    int64_t ms(int64_t count) const { return count * frequency_ / 1000; }

    int64_t frequency_;
    Audio audio_;
    std::map<uint64_t, Stream> streams_;
    std::map<uint32_t, Pump> pumps_;        // by thread
};
}

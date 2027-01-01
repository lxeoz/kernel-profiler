#pragma once
#include "trace/kernel_events.h"

#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace kprof
{
struct ManagedMethod
{
    uint64_t start = 0;
    uint32_t size = 0;
    std::string name;       // Namespace.Type.Method
};

// From the .NET events that carry names. Nothing if the address is not one of a program or there is no name.
std::optional<ManagedMethod> decodeManagedMethod(Payload data);

// Functions that .NET compiled in each process, over time: an address is used again once its function is discarded. First pass all
// the events in time order, then call finish(), then look addresses up. A function can have several places, because .NET recompiles
// those that are used most, but it keeps a single index.
class ManagedCode
{
public:
    void onEvent(const EVENT_RECORD& record);
    void load(uint32_t pid, const ManagedMethod& method, int64_t time);
    void unload(uint32_t pid, const ManagedMethod& method, int64_t time);
    void listed(uint32_t pid, const ManagedMethod& method);             // it was already there, since an unknown time
    void unloadAll(uint32_t pid, int64_t time);                         // the process has ended
    void finish(int64_t frequency);

    // Index of its name. `permanent`: from that time on, the answer is always the same.
    std::optional<uint32_t> find(uint32_t pid, uint64_t address, int64_t time, bool& permanent) const;
    std::vector<std::string> takeNames() { return std::move(names_); }

private:
    struct Place
    {
        uint64_t start, end;
        int64_t t0, t1;
        uint32_t name;
        uint64_t reach;     // highest `end` of this place and the previous ones
    };
    struct Space
    {
        std::vector<Place> places;
        std::unordered_map<uint64_t, size_t> latest;    // start -> last place that used it
        int64_t born = 0;                               // end of the previous process with this PID
    };

    Place* add(uint32_t pid, const ManagedMethod& method, int64_t t0);
    static Place* latestOf(Space& space, uint64_t start);

    std::unordered_map<uint32_t, Space> spaces_;        // by PID
    std::vector<std::string> names_;
    std::unordered_map<std::string, uint32_t> nameIds_;
    int64_t grace_ = 0;                                 // ticks that a function can run before .NET announces it
};
}

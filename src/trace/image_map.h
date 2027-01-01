#pragma once
#include "model/trace.h"
#include "trace/kernel_events.h"
#include "trace/managed_code.h"

#include <map>
#include <tuple>
#include <unordered_map>

namespace kprof
{
constexpr bool isKernelAddress(uint64_t address) { return address >= 0xFFFF800000000000ull; }

// Images loaded in each process over time. First record all events in time order, then call
// finish(); from then on addresses can be resolved.
class ImageMap
{
public:
    void record(const ImageEvent& image, Phase phase, int64_t time);
    void unloadAll(uint32_t pid, int64_t time);     // the process has ended
    void finish(int64_t frequency = 0);
    // Code that is in no file. It takes its events before finish(), like record().
    ManagedCode& managed() { return managed_; }

    // If no image contains the address, it is a function of .NET (see managedFrame) or the module is
    // kNoModule, and then the RVA only tells a kernel address (1) from a user one (0). `permanent`:
    // the result would be the same at any other time.
    Frame resolve(uint32_t pid, uint64_t address, int64_t time, bool* permanent = nullptr) const;

    // Indexed by frameModule().
    std::vector<Module> takeModules() { return std::move(modules_); }

private:
    struct Range
    {
        uint64_t base, end;
        int64_t t0, t1;
        uint32_t module;
        uint64_t reach;     // highest `end` of this range and the previous ones
    };
    struct Space
    {
        std::vector<Range> ranges;
        std::unordered_map<uint64_t, size_t> latest;    // base -> last range that used it

        void add(const ImageEvent& image, int64_t t0, int64_t t1, uint32_t module);
    };

    uint32_t moduleIndex(const ImageEvent& image);

    std::unordered_map<uint32_t, Space> spaces_;        // by PID; the kernel uses 0
    std::vector<Module> modules_;
    ManagedCode managed_;
    std::map<std::tuple<std::wstring, uint32_t, uint32_t>, uint32_t> moduleIds_;
};
}

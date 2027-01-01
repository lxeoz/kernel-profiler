#pragma once
#include "model/trace.h"
#include "trace/kernel_events.h"

#include <windows.h>
#include <evntcons.h>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace kprof
{
// Function names stored inside the capture, as events of a private provider. Each event can be read on its
// own: it says which file it is about and holds part of its names.
extern const EVENT_DESCRIPTOR kPackedNamesEvent;

struct PackedModule
{
    Module module;
    PackedNames names;
};

// The payloads of the events that hold those names, none longer than `largest` bytes.
std::vector<std::vector<uint8_t>> encodePackedNames(const Module& module, const PackedNames& names, size_t largest);
// Empty if anything in it is inconsistent. Its lists are not sorted yet: PackedNamesReader::take does it.
std::optional<PackedModule> decodePackedNames(Payload data);

// Gathers the names of a capture.
class PackedNamesReader
{
public:
    void onEvent(const EVENT_RECORD& record);
    void add(PackedModule part);
    // By index in modules. Names of a file that is not exactly one of them are left out.
    std::map<uint32_t, PackedNames> take(const std::vector<Module>& modules);

private:
    using Identity = std::tuple<std::wstring, uint32_t, uint32_t>;
    static Identity identityOf(const Module& module) { return { module.path, module.timeDateStamp, module.size }; }

    std::map<Identity, PackedNames> found_;
    size_t taken_ = 0;                  // memory used so far, in bytes
};
}

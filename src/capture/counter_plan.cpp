#include "capture/counter_plan.h"
#include "base/text.h"

#include <windows.h>
#include <evntrace.h>
#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <string_view>

namespace kprof
{
namespace
{
constexpr ULONG kTimer = 0;
constexpr size_t kMaxCounted = 8;                   // the most that trace/counter_reader reads

// The name of each counter depends on the processor; the first one that exists is used.
constexpr std::initializer_list<std::string_view> kCycles = { "TotalCycles", "UnhaltedCoreCycles", "UnhaltedCoreCyclesFixed" };
constexpr std::initializer_list<std::string_view> kInstructions = { "InstructionRetired", "InstructionsRetired", "InstructionsRetiredFixed" };
constexpr std::initializer_list<std::string_view> kCacheMisses = { "CacheMisses", "LLCMisses" };
constexpr std::initializer_list<std::string_view> kBranchMisses = { "BranchMispredictions", "BranchMispredictsRetired" };

const CounterSource* find(const CounterAvailability& available, std::string_view name)
{
    auto found = std::ranges::find_if(available.sources, [&](const CounterSource& s) { return equalsNoCase(s.name, name); });
    return found == available.sources.end() ? nullptr : &*found;
}

const CounterSource* findAny(const CounterAvailability& available, std::initializer_list<std::string_view> names)
{
    for (std::string_view name : names)
        if (const CounterSource* source = find(available, name)) return source;
    return nullptr;
}
}

Result<CounterAvailability> queryCounters()
{
    CounterAvailability available;
    std::vector<BYTE> buffer(16 << 10);
    ULONG size = 0, status = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        status = TraceQueryInformation(0, TraceProfileSourceListInfo, buffer.data(), (ULONG)buffer.size(), &size);
        if (status != ERROR_BAD_LENGTH && status != ERROR_INSUFFICIENT_BUFFER && status != ERROR_MORE_DATA) break;
        buffer.resize(buffer.size() * 4);
    }
    if (status != ERROR_SUCCESS) return fail("Windows does not say which counters there are: " + describeWin32(status));

    constexpr size_t kText = offsetof(PROFILE_SOURCE_INFO, Description);
    size = std::min(size, (ULONG)buffer.size());
    for (size_t offset = 0; offset + kText < size;)
    {
        const auto* info = reinterpret_cast<const PROFILE_SOURCE_INFO*>(buffer.data() + offset);
        const size_t end = info->NextEntryOffset ? std::min<size_t>(offset + info->NextEntryOffset, size) : size;
        const size_t room = end > offset + kText ? (end - offset - kText) / sizeof(wchar_t) : 0;
        std::wstring_view name(info->Description, room);
        name = name.substr(0, name.find(L'\0'));
        if (info->Source != kTimer && !name.empty()) available.sources.push_back({ info->Source, narrow(name) });
        if (!info->NextEntryOffset) break;
        offset += info->NextEntryOffset;
    }
    // Before Windows 10 1903 there is no way to ask: assume the usual number, and recording fails if it is too many.
    ULONG atOnce = 0;
    available.atOnce = TraceQueryInformation(0, TraceMaxPmcCounterQuery, &atOnce, sizeof(atOnce), &size) == ERROR_SUCCESS ? atOnce : 4;
    return available;
}

Result<CounterPlan> planCounters(const CounterAvailability& available, const std::vector<std::string>& names)
{
    if (available.sources.empty())
        return fail("this PC does not offer the counters of its processor to Windows. It happens inside virtual machines, and on some processors while Hyper-V or memory integrity is on");
    const CounterSource *cycles = findAny(available, kCycles), *instructions = findAny(available, kInstructions);
    if (!cycles || !instructions) return fail("this PC does not count both cycles and instructions");

    CounterPlan plan{ .counted = { *cycles, *instructions } };
    auto add = [&](const CounterSource& source) {
        if (!std::ranges::contains(plan.counted, source.id, &CounterSource::id)) plan.counted.push_back(source);
    };
    for (const std::string& name : names)
    {
        const CounterSource* source = find(available, name);
        if (!source) return fail("there is no counter called \"" + name + "\". \"kprof counters\" lists them");
        add(*source);
    }
    const CounterSource* misses = findAny(available, kCacheMisses);
    if (names.empty())
        for (const CounterSource* source : { misses, findAny(available, kBranchMisses) })
            if (source) add(*source);

    // The sampling timer takes one.
    const size_t room = std::min<size_t>(available.atOnce ? available.atOnce - 1 : 0, kMaxCounted);
    if (plan.counted.size() > room)
    {
        if (!names.empty()) return fail("this PC can only count " + std::to_string(room) + " things at once, and that includes cycles and instructions");
        if (room < 2) return fail("this PC cannot count cycles and instructions at once");
        plan.counted.resize(room);
    }
    if (misses && plan.counted.size() < room) plan.sampled = *misses;
    return plan;
}
}

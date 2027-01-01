#include "capture/hardware_counters.h"
#include "base/event_sources.h"

namespace kprof
{
namespace
{
constexpr ULONG kTimer = 0;
// Exists while the samples are triggered by a counter.
constexpr wchar_t kNoteKey[] = L"SOFTWARE\\Kernel-Profiler-Counters";

bool readNote()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kNoteKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    RegCloseKey(key);
    return true;
}

void writeNote()
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kNoteKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_READ, nullptr, &key, nullptr) == ERROR_SUCCESS) RegCloseKey(key);
}

ULONG writeSampledSource(ULONG source) { return TraceSetInformation(0, TraceProfileSourceConfigInfo, &source, sizeof(source)); }

bool restoreSampledSource()
{
    const bool restored = writeSampledSource(kTimer) == ERROR_SUCCESS;
    if (restored) RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kNoteKey, 0, 0);
    return restored;
}
}

CounterCapture::~CounterCapture()
{
    if (sourceChanged_) restoreSampledSource();
}

bool CounterCapture::leftBehind() { return readNote(); }
bool CounterCapture::recover() { return readNote() && restoreSampledSource(); }

Result<void> CounterCapture::start(TRACEHANDLE session, CounterPlan plan)
{
    std::vector<ULONG> ids;
    for (const CounterSource& source : plan.counted) ids.push_back(source.id);
    ULONG status = ERROR_SUCCESS;
    // Another program may be using some: drop the last ones, down to the two that matter most.
    for (;; ids.pop_back())
    {
        status = TraceSetInformation(session, TracePmcCounterListInfo, ids.data(), (ULONG)(ids.size() * sizeof(ULONG)));
        if (status != ERROR_BUSY || ids.size() <= 2) break;
    }
    if (status == ERROR_BUSY) return fail("another program is already using the counters of the processor");
    if (status != ERROR_SUCCESS) return fail(describeWin32(status));

    CLASSIC_EVENT_ID events[] = { { source::Thread, source::kernel_event::ContextSwitch, {} }, { source::PerfInfo, source::kernel_event::SampledProfile, {} } };
    status = TraceSetInformation(session, TracePmcEventListInfo, events, sizeof(events));
    if (status != ERROR_SUCCESS) return fail(describeWin32(status));
    active_.counted.assign(plan.counted.begin(), plan.counted.begin() + (ptrdiff_t)ids.size());

    // If this fails, everything else is still counted.
    if (plan.sampled && ids.size() == plan.counted.size() && sample(session, *plan.sampled) == ERROR_SUCCESS) active_.sampled = plan.sampled;
    return {};
}

ULONG CounterCapture::sample(TRACEHANDLE session, const CounterSource& source)
{
    // This flag is not one of EnableFlags but of the extended groups, which can only be written all together.
    constexpr ULONG kPmcProfileWord = 1, kPmcProfileBit = 0x400;
    ULONG groups[8]{}, size = 0;
    ULONG status = TraceQueryInformation(session, TraceSystemTraceEnableFlagsInfo, groups, sizeof(groups), &size);
    if (status != ERROR_SUCCESS) return status;

    writeNote();                            // before the change: the program can be killed in between
    sourceChanged_ = true;
    status = writeSampledSource(source.id);
    if (status != ERROR_SUCCESS) return status;
    groups[kPmcProfileWord] |= kPmcProfileBit;
    return TraceSetInformation(session, TraceSystemTraceEnableFlagsInfo, groups, sizeof(groups));
}

void CounterCapture::describe(Environment& environment) const
{
    if (active_.counted.empty()) return;
    std::string names;
    for (const CounterSource& source : active_.counted) names += (names.empty() ? "" : ",") + source.name;
    environment.emplace_back("hardware_counters", names);
    if (active_.sampled) environment.emplace_back("sampled_counter", active_.sampled->name);
}
}

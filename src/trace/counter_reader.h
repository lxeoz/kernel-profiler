#pragma once
#include "trace/counter_timeline.h"
#include "trace/environment_event.h"

#include <evntcons.h>
#include <map>
#include <set>

namespace kprof
{
// What the first pass finds out about the counters, needed to interpret any reading.
class CounterOutline
{
public:
    void onNames(std::vector<std::string> names) { if (!names.empty()) names_ = std::move(names); }
    void onStatus(const CounterStatusEvent& event) { if (event.disturbed) disturbed_.insert(event.cpu); }
    void onSource(CounterSourceEvent event) { sources_[event.source] = std::move(event); }

    // A snapshot has neither the events that Windows writes when a recording starts nor those of its end.
    // In that case `environment` says what was recorded.
    void finish(const EnvironmentList& environment);

private:
    friend class CounterReader;
    std::vector<std::string> names_;
    std::string sampledName_;
    std::set<uint32_t> disturbed_;
    std::map<uint32_t, CounterSourceEvent> sources_;
};

// Fills Trace::counters from the events of the second pass.
class CounterReader
{
public:
    CounterReader(CounterOutline outline, uint32_t cpus, int64_t frequency);

    void onEvent(const EVENT_RECORD& record, uint32_t cpu, int64_t time);   // a context switch or a sample
    // Whether the sample belongs to the counter being kept.
    bool wants(const CounterSampleEvent& event);
    void addSample(const CounterSample& sample) { counters_.samples.push_back(sample); }
    Counters finish();

private:
    CounterOutline outline_;
    CounterTimeline timeline_;
    Counters counters_;
    uint32_t source_ = 0;                   // the first counter sampled, the only one kept: adding up different ones would mean nothing
};
}

#include "analysis/system_series.h"
#include "analysis/cpu_layout.h"

#include <algorithm>
#include <format>
#include <map>

namespace kprof
{
namespace
{
StepSeries::Extremes joined(StepSeries::Extremes a, StepSeries::Extremes b) { return { std::min(a.least, b.least), std::max(a.most, b.most) }; }

// A program that ended no longer uses memory.
void close(std::vector<StepSeries::Step>& steps, const Trace& trace, uint32_t process)
{
    if (const int64_t end = trace.processes[process].t1; !steps.empty() && end < trace.end) steps.push_back({ std::max(end, steps.back().time), 0 });
}

StepSeries averageSpeed(const std::vector<StepSeries>& cpus, int64_t end)
{
    struct Change { int64_t time; uint32_t cpu; uint64_t percent; };
    std::vector<Change> changes;
    for (uint32_t cpu = 0; cpu < cpus.size(); ++cpu)
        for (const StepSeries::Step& step : cpus[cpu].steps()) changes.push_back({ step.time, cpu, step.value });
    std::ranges::stable_sort(changes, {}, &Change::time);
    std::vector<uint64_t> now(cpus.size());
    std::vector<StepSeries::Step> steps;
    uint64_t sum = 0, known = 0;
    for (const Change& change : changes)
    {
        known += !now[change.cpu];                  // no speed is ever 0
        sum = sum - now[change.cpu] + change.percent;
        now[change.cpu] = change.percent;
        steps.push_back({ change.time, (sum + known / 2) / known });
    }
    return { std::move(steps), end };
}

std::vector<LimitSpan> limitSpans(const Trace& trace)
{
    struct Limits { uint32_t firmware = 100, thermal = 100; };
    std::map<uint32_t, Limits> limits;              // only the CPUs that have one
    std::vector<LimitSpan> spans;
    LimitSpan open;
    auto change = [&](int64_t time) {
        LimitSpan next{ .t0 = time, .t1 = time };
        for (const auto& [cpu, l] : limits)
        {
            const uint32_t percent = std::min(l.firmware, l.thermal);
            ++next.cpus;
            if (percent < next.percent) next.percent = percent, next.reason = l.thermal <= l.firmware ? SystemTrouble::Heat : SystemTrouble::Firmware;
        }
        if (next.cpus == open.cpus && next.percent == open.percent && next.reason == open.reason) return;
        open.t1 = time;
        if (open.cpus && open.t1 > open.t0) spans.push_back(open);
        open = next;
    };
    for (const ProcessorEvent& event : trace.system.processors)
    {
        if (event.kind != ProcessorEventKind::FirmwareLimit && event.kind != ProcessorEventKind::ThermalLimit) continue;
        Limits& l = limits[event.cpu];
        (event.kind == ProcessorEventKind::FirmwareLimit ? l.firmware : l.thermal) = std::min(event.percent, 100u);
        if (l.firmware == 100 && l.thermal == 100) limits.erase(event.cpu);
        change(event.time);
    }
    limits.clear();
    change(std::max(trace.end, open.t0));
    return spans;
}
}

StepSeries::StepSeries(std::vector<Step> steps, int64_t end) : end_(end)
{
    for (const Step& step : steps)
    {
        if (step.time >= end) break;
        if (!steps_.empty() && steps_.back().time == step.time) steps_.pop_back();      // of several at the same time, the last one wins
        if (steps_.empty() || steps_.back().value != step.value) steps_.push_back(step);
    }
    if (steps_.empty()) return;
    const size_t count = steps_.size();
    tree_.resize(count * 2);
    for (size_t i = 0; i < count; ++i) tree_[count + i] = steps_[i].value == kUnknown ? Extremes{} : Extremes{ steps_[i].value, steps_[i].value };
    for (size_t i = count - 1; i > 0; --i) tree_[i] = joined(tree_[i * 2], tree_[i * 2 + 1]);
}

size_t StepSeries::holding(int64_t time) const
{
    const auto next = std::ranges::upper_bound(steps_, time, {}, &Step::time);
    return next == steps_.begin() || time >= end_ ? steps_.size() : (size_t)(next - steps_.begin()) - 1;
}

std::optional<uint64_t> StepSeries::at(int64_t time) const
{
    const size_t index = holding(time);
    return index < steps_.size() && steps_[index].value != kUnknown ? std::optional(steps_[index].value) : std::nullopt;
}

std::optional<StepSeries::Extremes> StepSeries::within(int64_t t0, int64_t t1) const
{
    if (steps_.empty() || t0 >= end_ || t1 <= steps_[0].time || t1 <= t0) return std::nullopt;
    const size_t count = steps_.size(), first = holding(t0);
    size_t from = (first < count ? first : 0) + count, to = (size_t)(std::ranges::lower_bound(steps_, t1, {}, &Step::time) - steps_.begin()) + count;
    Extremes all;
    for (; from < to; from /= 2, to /= 2)
    {
        if (from & 1) all = joined(all, tree_[from++]);
        if (to & 1) all = joined(all, tree_[--to]);
    }
    return all.least <= all.most ? std::optional(all) : std::nullopt;
}

int64_t StepSeries::changeAfter(int64_t time) const
{
    if (time >= end_ || steps_.empty()) return INT64_MAX;
    const auto next = std::ranges::upper_bound(steps_, time, {}, &Step::time);
    return next == steps_.end() ? end_ : next->time;
}

StepSeries memoryInUse(const Trace& trace)
{
    const uint64_t total = totalMemory(trace);
    std::vector<StepSeries::Step> steps;
    if (total)
        for (const MemoryReading& reading : trace.system.memory) steps.push_back({ reading.time, total - std::min(total, reading.available) });
    return { std::move(steps), trace.end };
}

ProgramMemorySeries programMemory(const Trace& trace, uint32_t process)
{
    std::vector<StepSeries::Step> inRam, own, promised;
    if (process >= trace.processes.size()) return {};
    for (const ProcessMemoryReading& reading : trace.system.processMemory)
    {
        if (reading.process != process) continue;
        inRam.push_back({ reading.time, reading.inRam });
        own.push_back({ reading.time, reading.own });
        promised.push_back({ reading.time, reading.promised });
    }
    for (auto* steps : { &inRam, &own, &promised }) close(*steps, trace, process);
    return { { std::move(inRam), trace.end }, { std::move(own), trace.end }, { std::move(promised), trace.end } };
}

std::vector<VideoMemorySeries> videoMemory(const Trace& trace, uint32_t process)
{
    struct Steps { std::vector<StepSeries::Step> used, budget, movedOut; };
    std::map<uint64_t, Steps> cards;
    if (process >= trace.processes.size()) return {};
    for (const VideoMemoryReading& reading : trace.system.videoMemory)
    {
        if (reading.process != process) continue;
        Steps& card = cards[reading.adapter];
        (reading.kind == VideoMemoryKind::Budget ? card.budget : reading.kind == VideoMemoryKind::Used ? card.used : card.movedOut).push_back({ reading.time, reading.bytes });
    }
    std::vector<VideoMemorySeries> all;
    for (auto& [adapter, card] : cards)
    {
        for (auto* steps : { &card.used, &card.movedOut }) close(*steps, trace, process);
        VideoMemorySeries series{ adapter, { std::move(card.used), trace.end }, { std::move(card.budget), trace.end }, { std::move(card.movedOut), trace.end } };
        if (series.used.extremes().most) all.push_back(std::move(series));
    }
    std::ranges::stable_sort(all, std::ranges::greater{}, [](const VideoMemorySeries& s) { return s.used.extremes().most; });
    return all;
}

ProcessorSeries processorSeries(const Trace& trace)
{
    ProcessorSeries series;
    std::vector<std::vector<StepSeries::Step>> cpus(trace.cpus);
    for (const ProcessorSpeed& speed : trace.system.speeds)
        if (speed.cpu < cpus.size() && speed.percent) cpus[speed.cpu].push_back({ speed.t0, speed.percent });
    for (auto& steps : cpus) series.cpus.emplace_back(std::move(steps), trace.end);
    series.speed = averageSpeed(series.cpus, trace.end);

    std::vector<bool> parked(trace.cpus);
    std::vector<StepSeries::Step> count;
    uint64_t now = 0;
    for (const ProcessorEvent& event : trace.system.processors)
    {
        const bool parks = event.kind == ProcessorEventKind::Parked;
        if (event.cpu >= parked.size() || (!parks && event.kind != ProcessorEventKind::Unparked)) continue;
        if (parked[event.cpu] != parks) now = parks ? now + 1 : now - 1;
        parked[event.cpu] = parks;
        count.push_back({ event.time, now });
    }
    series.parked = { std::move(count), trace.end };
    series.limits = limitSpans(trace);
    return series;
}

namespace
{
std::string speedText(std::optional<uint32_t> normal, uint64_t percent)
{
    return normal ? std::format("{:.2f} GHz", (double)*normal * (double)percent / 100'000) : std::format("{}%", percent);
}
}

std::string speedText(const Trace& trace, uint64_t percent) { return speedText(normalMhz(trace), percent); }
std::string speedText(const Trace& trace, uint32_t cpu, uint64_t percent) { return speedText(normalMhz(trace, cpu), percent); }

std::string speedRangeText(const Trace& trace, const ProcessorSeries& processor, int64_t time)
{
    // Percentages of different normal speeds cannot be compared, so GHz are used if they are known.
    std::vector<std::optional<uint32_t>> normal;
    for (uint32_t cpu = 0; cpu < processor.cpus.size(); ++cpu) normal.push_back(normalMhz(trace, cpu));
    const bool known = !std::ranges::contains(normal, std::nullopt);
    uint64_t least = UINT64_MAX, most = 0;
    for (size_t cpu = 0; cpu < normal.size(); ++cpu)
        if (const auto percent = processor.cpus[cpu].at(time))
        {
            const uint64_t speed = known ? *percent * *normal[cpu] : *percent;
            least = std::min(least, speed), most = std::max(most, speed);
        }
    if (least >= most) return {};
    return known ? std::format("from {:.2f} GHz to {:.2f} GHz", (double)least / 100'000, (double)most / 100'000) : std::format("from {}% to {}% of the normal speed of each", least, most);
}

std::vector<ProgramMemory> memoryByProgram(const Trace& trace, int64_t t0, int64_t t1)
{
    std::map<uint32_t, ProgramMemory> programs;
    std::map<uint32_t, uint64_t> first;             // promised, when the range starts or on its first reading
    auto of = [&](uint32_t process) -> ProgramMemory& { return programs.try_emplace(process, ProgramMemory{ .process = process }).first->second; };
    for (const ProcessMemoryReading& reading : trace.system.processMemory)
    {
        if (reading.time >= t1) break;
        ProgramMemory& p = of(reading.process);
        // Before the range, each reading replaces the previous one.
        const auto [start, isFirst] = first.try_emplace(reading.process, reading.promised);
        const bool restart = isFirst || reading.time <= t0;
        if (restart) start->second = reading.promised;
        p.inRam = reading.inRam, p.own = reading.own, p.promised = reading.promised;
        p.mostInRam = restart ? p.inRam : std::max(p.mostInRam, p.inRam);
        p.mostPromised = restart ? p.promised : std::max(p.mostPromised, p.promised);
        p.grew = (int64_t)p.promised - (int64_t)start->second;
    }

    struct Card { uint64_t used = 0, movedOut = 0; };
    std::map<uint32_t, std::map<uint64_t, Card>> cards;
    for (const VideoMemoryReading& reading : trace.system.videoMemory)
    {
        if (reading.time >= t1) break;
        if (reading.kind == VideoMemoryKind::Budget) continue;
        auto& own = cards[reading.process];
        (reading.kind == VideoMemoryKind::Used ? own[reading.adapter].used : own[reading.adapter].movedOut) = reading.bytes;
        Card sum;
        for (const auto& [adapter, card] : own) sum.used += card.used, sum.movedOut += card.movedOut;
        ProgramMemory& p = of(reading.process);
        const bool restart = reading.time <= t0;
        p.video = sum.used;
        p.mostVideo = restart ? sum.used : std::max(p.mostVideo, sum.used);
        p.mostMovedOut = restart ? sum.movedOut : std::max(p.mostMovedOut, sum.movedOut);
    }

    std::vector<ProgramMemory> list;
    for (const auto& [process, p] : programs)
        if (trace.processes[process].t1 > t0 && (p.mostInRam || p.mostPromised || p.mostVideo || p.mostMovedOut)) list.push_back(p);
    std::ranges::stable_sort(list, std::ranges::greater{}, [](const ProgramMemory& p) { return std::pair(p.mostInRam, p.mostVideo); });
    return list;
}
}

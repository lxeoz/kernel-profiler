#include "analysis/system_notes.h"
#include "analysis/gpu_clock.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace kprof
{
namespace
{
constexpr uint64_t kMB = 1ull << 20;
constexpr uint64_t kDemoted = 16 * kMB;       // moved out of the graphics card; less than this does not mean that it is full

void noteMemory(const Trace& trace, int64_t t0, int64_t t1, std::vector<SystemNote>& notes)
{
    // Memory is read twice a second, so the reading before the range also counts.
    const MemoryReading* least = nullptr;
    for (const MemoryReading& reading : trace.system.memory)
        if (reading.time <= t1 && reading.time + trace.frequency >= t0 && (!least || reading.available < least->available)) least = &reading;
    if (least && least->available < lowMemory(trace))
        notes.push_back({ SystemTrouble::Memory, std::format("The PC was almost out of memory: only {} were available.", sizeText(least->available)) });
}

void noteVideoMemory(const Trace& trace, uint32_t process, int64_t t0, int64_t t1, std::vector<SystemNote>& notes)
{
    struct Card { std::optional<uint64_t> budget; uint64_t used = 0, demoted = 0, mostDemoted = 0, over = 0, overBudget = 0; };
    std::map<uint64_t, Card> cards;
    // Each reading holds until the next one, so the range starts with the last reading before it.
    auto check = [](Card& card)
    {
        card.mostDemoted = std::max(card.mostDemoted, card.demoted);
        if (card.budget && *card.budget && card.used > *card.budget && card.used > card.over) card.over = card.used, card.overBudget = *card.budget;
    };
    bool inside = false;
    for (const VideoMemoryReading& reading : trace.system.videoMemory)
    {
        if (reading.time > t1) break;
        if (!inside && reading.time >= t0) { inside = true; for (auto& [id, card] : cards) check(card); }
        if (reading.process != process) continue;
        Card& card = cards[reading.adapter];
        if (reading.kind == VideoMemoryKind::Budget) card.budget = reading.bytes;
        else (reading.kind == VideoMemoryKind::Used ? card.used : card.demoted) = reading.bytes;
        if (inside) check(card);
    }
    if (!inside) for (auto& [id, card] : cards) check(card);
    for (const auto& [id, card] : cards)
    {
        if (card.mostDemoted >= kDemoted)
            notes.push_back({ SystemTrouble::VideoMemory, std::format("The video memory was full: {} of this program did not fit in the graphics card and were moved to normal memory, which is much slower.", sizeText(card.mostDemoted)) });
        else if (card.over)
            notes.push_back({ SystemTrouble::VideoMemory, std::format("The program was using {} of video memory, more than the {} that Windows was giving it.", sizeText(card.over), sizeText(card.overBudget)) });
    }
}

void noteLimits(const Trace& trace, int64_t t0, int64_t t1, std::vector<SystemNote>& notes)
{
    for (ProcessorEventKind kind : { ProcessorEventKind::ThermalLimit, ProcessorEventKind::FirmwareLimit })
    {
        std::map<uint32_t, uint32_t> now;       // percent by CPU, at t0
        std::set<uint32_t> limited;
        uint32_t lowest = 100;
        auto hold = [&](uint32_t cpu, uint32_t percent) { if (percent < 100) { limited.insert(cpu); lowest = std::min(lowest, percent); } };
        for (const ProcessorEvent& event : trace.system.processors)
        {
            if (event.kind != kind || event.time > t1) continue;
            if (event.time >= t0) hold(event.cpu, event.percent);
            else now[event.cpu] = event.percent;
        }
        for (const auto& [cpu, percent] : now) hold(cpu, percent);
        if (limited.empty()) continue;
        const bool heat = kind == ProcessorEventKind::ThermalLimit;
        notes.push_back({ heat ? SystemTrouble::Heat : SystemTrouble::Firmware, std::format("{} {} of {} CPUs to {}% of their normal speed.",
            heat ? "To cool the processor down, the PC was limiting" : "The firmware of the PC was limiting", limited.size(), trace.cpus, lowest) });
    }
}

void noteSlowGpu(const Trace& trace, uint32_t process, int64_t t0, int64_t t1, std::vector<SystemNote>& notes)
{
    std::optional<SlowGpuSpan> slowest;
    for (const SlowGpuSpan& span : slowGpuSpans(trace, process))
        if (span.t0 <= t1 && span.t1 >= t0 && (!slowest || span.mhz < slowest->mhz)) slowest = span;
    if (slowest) notes.push_back({ SystemTrouble::SlowGpu, slowGpuText(*slowest) });
}
}

uint64_t totalMemory(const Trace& trace)
{
    uint64_t total = 0;
    if (const std::string* ram = trace.setting("ram_mb")) std::from_chars(ram->data(), ram->data() + ram->size(), total);
    return std::min(total, 1ull << 30) * kMB;       // the limit avoids an overflow with a damaged capture
}

uint64_t lowMemory(const Trace& trace)
{
    const uint64_t total = totalMemory(trace);
    return total ? std::clamp<uint64_t>(total / 64, 256 * kMB, 1024 * kMB) : 512 * kMB;
}

std::string sizeText(uint64_t bytes)
{
    if (bytes >= 1024 * kMB) return std::format("{:.1f} GB", (double)bytes / (1024.0 * kMB));
    if (bytes >= kMB) return std::format("{:.{}f} MB", (double)bytes / (double)kMB, bytes < 10 * kMB ? 1 : 0);
    return bytes >= 1024 ? std::format("{} KB", (bytes + 512) / 1024) : std::format("{} bytes", bytes);
}

std::vector<SystemNote> systemTroubles(const Trace& trace, uint32_t process, int64_t t0, int64_t t1)
{
    std::vector<SystemNote> notes;
    noteMemory(trace, t0, t1, notes);
    noteVideoMemory(trace, process, t0, t1, notes);
    noteLimits(trace, t0, t1, notes);
    noteSlowGpu(trace, process, t0, t1, notes);
    return notes;
}

std::vector<TroubleSpan> troubleSpans(const Trace& trace, uint32_t process)
{
    std::vector<TroubleSpan> spans;
    const uint64_t low = lowMemory(trace);
    for (const MemoryReading& reading : trace.system.memory)
        if (reading.available < low) spans.push_back({ SystemTrouble::Memory, reading.time, reading.time + trace.frequency });

    // Opens and closes a span as the trouble comes and goes.
    auto follow = [&](SystemTrouble trouble, std::optional<int64_t>& since, bool now, int64_t time)
    {
        if (now && !since) since = time;
        else if (!now && since) spans.push_back({ trouble, *std::exchange(since, {}), time });
    };
    struct Card { uint64_t budget = 0, used = 0, demoted = 0; };
    std::map<uint64_t, Card> cards;
    std::optional<int64_t> since;
    for (const VideoMemoryReading& reading : trace.system.videoMemory)
    {
        if (reading.process != process) continue;
        Card& card = cards[reading.adapter];
        (reading.kind == VideoMemoryKind::Budget ? card.budget : reading.kind == VideoMemoryKind::Used ? card.used : card.demoted) = reading.bytes;
        follow(SystemTrouble::VideoMemory, since, std::ranges::any_of(cards, [](const auto& entry) { return entry.second.demoted >= kDemoted || (entry.second.budget && entry.second.used > entry.second.budget); }), reading.time);
    }
    follow(SystemTrouble::VideoMemory, since, false, INT64_MAX);

    for (const auto& [kind, trouble] : { std::pair(ProcessorEventKind::ThermalLimit, SystemTrouble::Heat), std::pair(ProcessorEventKind::FirmwareLimit, SystemTrouble::Firmware) })
    {
        std::set<uint32_t> limited;
        for (const ProcessorEvent& event : trace.system.processors)
        {
            if (event.kind != kind) continue;
            if (event.percent < 100) limited.insert(event.cpu); else limited.erase(event.cpu);
            follow(trouble, since, !limited.empty(), event.time);
        }
        follow(trouble, since, false, INT64_MAX);
    }
    for (const SlowGpuSpan& span : slowGpuSpans(trace, process)) spans.push_back({ SystemTrouble::SlowGpu, span.t0, span.t1 });
    return spans;
}

std::vector<std::string> systemNotes(const Trace& trace, uint32_t process, int64_t t0, int64_t t1)
{
    std::vector<std::string> texts;
    for (SystemNote& note : systemTroubles(trace, process, t0, t1)) texts.push_back(std::move(note.text));
    return texts;
}

SystemSummary summarizeSystem(const Trace& trace)
{
    SystemSummary summary;
    for (const MemoryReading& reading : trace.system.memory) summary.leastAvailable = std::min(summary.leastAvailable.value_or(UINT64_MAX), reading.available);
    std::set<uint32_t> parked;
    for (const ProcessorEvent& event : trace.system.processors)
    {
        if (event.kind == ProcessorEventKind::Parked) parked.insert(event.cpu);
        else if (event.kind == ProcessorEventKind::Unparked) parked.erase(event.cpu);
        else continue;
        summary.mostParked = std::max(summary.mostParked.value_or(0), (uint32_t)parked.size());
    }
    return summary;
}
}

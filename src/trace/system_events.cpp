#include "trace/system_events.h"
#include "base/event_sources.h"
#include "trace/payload_reader.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr uint64_t kPage = 4096;
constexpr uint64_t kMaxPages = 1ull << 40;      // far beyond any PC: keeps the sums from overflowing

uint64_t pages(Reader& in) { return std::min(in.get<uint64_t>(), kMaxPages); }

ProcessorNumber processorNumber(Reader& in)
{
    ProcessorNumber processor{};
    processor.group = in.get<uint16_t>();
    processor.number = in.get<uint8_t>();
    return processor;
}

// The common start of the video memory events: the new amount, the old one, the graphics card and the process.
VideoMemoryEvent amount(Reader& in)
{
    VideoMemoryEvent event{};
    event.bytes = in.get<uint64_t>();
    in.skip(8);
    event.adapter = in.get<uint64_t>();
    event.pid = in.get<uint32_t>();
    in.skip(2);                         // index of the card among several linked ones
    return event;
}

template <class Event> std::optional<Event> checked(const Reader& in, const Event& event)
{
    return in.ok() ? std::optional(event) : std::nullopt;
}
}

std::optional<MemoryReading> decodeMemory(Payload data)
{
    Reader in(data);
    MemoryReading reading;
    const uint8_t priorities = in.get<uint8_t>();
    uint64_t available = pages(in) + pages(in);         // zeroed, and free
    reading.modified = pages(in) * kPage;
    in.skip(8 + 8);                                     // modified but not to be written to disk, and bad pages
    for (int i = 0; i < priorities; ++i) available += pages(in);
    in.skip((size_t)priorities * 8);                    // reused from each priority
    in.skip(8 + 8 + 8 + 8);                             // for the page file, both pools, and in use by drivers
    reading.available = available * kPage;
    reading.commit = pages(in) * kPage;
    return checked(in, reading);
}

std::optional<VideoMemoryEvent> decodeBudget(Payload data)
{
    Reader in(data);
    VideoMemoryEvent event = amount(in);
    in.skip(4);                                         // priority and visibility, new and old
    event.local = in.get<uint8_t>() == 0;
    return checked(in, event);
}

std::optional<VideoMemoryEvent> decodeUsage(Payload data)
{
    Reader in(data);
    VideoMemoryEvent event = amount(in);
    event.local = in.get<uint8_t>() == 0;
    return checked(in, event);
}

std::optional<VideoMemoryEvent> decodeDemoted(Payload data)
{
    Reader in(data);
    VideoMemoryEvent event = amount(in);
    event.local = true;                                 // the memory it was moved out of
    return checked(in, event);
}

std::optional<ProcessorNumber> decodeParking(Payload data)
{
    Reader in(data);
    in.skip(8);                                         // when it was decided
    return checked(in, processorNumber(in));
}

std::optional<ProcessorLimitEvent> decodeLimit(Payload data)
{
    Reader in(data);
    ProcessorLimitEvent event{};
    event.processor = processorNumber(in);
    event.percent = in.get<uint32_t>();
    return checked(in, event);
}

std::optional<ProcessorStateEvent> decodeProcessorState(Payload data)
{
    Reader in(data);
    ProcessorStateEvent event{};
    event.processor = processorNumber(in);
    event.parked = in.get<uint8_t>() != 0;
    event.firmwarePercent = in.get<uint32_t>();
    event.thermalPercent = in.get<uint32_t>();
    return checked(in, event);
}

std::optional<ProcessorSpeedEvent> decodeSpeed(Payload data)
{
    constexpr uint64_t kLongest = 1ull << 40;           // more than a day: keeps the sums from overflowing
    Reader in(data);
    ProcessorSpeedEvent event{};
    in.skip(8);                                         // when it was measured
    event.length = std::min(in.get<uint64_t>(), kLongest) + std::min(in.get<uint64_t>(), kLongest);     // idle and busy
    in.skip(4);                                         // the speed Windows asked for
    event.processor = processorNumber(in);
    event.percent = in.get<uint32_t>();
    return checked(in, event);
}

std::vector<ProcessMemoryEvent> decodeProcessMemory(Payload data)
{
    constexpr size_t kKnown = 4 + 4 * 8;                // each version of Windows adds figures after these
    constexpr uint32_t kFirstOfWindows = 0xFFFFFFF0;    // PIDs from here on are parts of the kernel, not processes
    Reader in(data);
    const uint32_t count = in.get<uint32_t>();
    if (!count || in.left() % count || in.left() / count < kKnown || (in.left() / count - kKnown) % 8) return {};
    const size_t rest = in.left() / count - kKnown;
    std::vector<ProcessMemoryEvent> events;
    for (uint32_t i = 0; i < count; ++i)
    {
        ProcessMemoryEvent event{};
        event.pid = in.get<uint32_t>();
        event.inRam = pages(in) * kPage;
        event.promised = pages(in) * kPage;
        in.skip(8);                                     // addresses it has reserved
        event.own = pages(in) * kPage;
        in.skip(rest);
        if (event.pid && event.pid < kFirstOfWindows) events.push_back(event);
    }
    return events;
}

void SystemEvents::onProcessMemory(Payload data, int64_t time)
{
    for (const ProcessMemoryEvent& event : decodeProcessMemory(data))
    {
        const auto [last, isNew] = last_.try_emplace(event.pid, event);
        if (!isNew && last->second.inRam == event.inRam && last->second.own == event.own && last->second.promised == event.promised) continue;
        last->second = event;
        state_.processMemory.push_back({ time, event.pid, event.inRam, event.own, event.promised });
    }
}

void SystemEvents::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const Payload data{ static_cast<const uint8_t*>(record.UserData), record.UserDataLength };
    const int64_t time = header.TimeStamp.QuadPart;
    const USHORT id = header.EventDescriptor.Id;
    if (header.ProviderId == source::ProcessorPower) return onProcessor(header.EventDescriptor, data, time);
    if (header.ProviderId == source::KernelMemory && id == 1 && header.EventDescriptor.Version == 1)
    {
        if (auto reading = decodeMemory(data)) reading->time = time, state_.memory.push_back(*reading);
        return;
    }
    if (header.ProviderId != source::DxgKrnl) return;
    std::optional<VideoMemoryEvent> event;
    VideoMemoryKind kind = VideoMemoryKind::Used;
    if (id == 366) event = decodeBudget(data), kind = VideoMemoryKind::Budget;
    else if (id == 367) event = decodeUsage(data);
    else if (id == 370) event = decodeDemoted(data), kind = VideoMemoryKind::Demoted;
    if (event && event->local) state_.videoMemory.push_back({ time, event->adapter, event->bytes, event->pid, kind });
}

std::optional<uint32_t> SystemEvents::cpuOf(ProcessorNumber processor) const
{
    if (processor.group >= groups_.size() || processor.number >= groups_[processor.group]) return std::nullopt;
    uint32_t first = 0;
    for (size_t group = 0; group < processor.group; ++group) first += groups_[group];
    return first + processor.number;
}

void SystemEvents::onProcessor(const EVENT_DESCRIPTOR& descriptor, Payload data, int64_t time)
{
    auto add = [&](ProcessorNumber processor, ProcessorEventKind kind, uint32_t percent = 100)
    {
        if (const auto cpu = cpuOf(processor)) state_.processors.push_back({ time, *cpu, kind, percent });
    };
    switch (descriptor.Id)
    {
    case 12:
        if (descriptor.Version < 1) break;              // version 0 does not have the real speed
        if (auto event = decodeSpeed(data); event && event->percent)
            if (const auto cpu = cpuOf(event->processor)) speeds_.push_back({ time, *cpu, *event });
        break;
    case 14:
    case 15:
        if (auto processor = decodeParking(data)) add(*processor, descriptor.Id == 14 ? ProcessorEventKind::Parked : ProcessorEventKind::Unparked);
        break;
    case 47:
    case 48:
        if (auto event = decodeLimit(data)) add(event->processor, descriptor.Id == 47 ? ProcessorEventKind::FirmwareLimit : ProcessorEventKind::ThermalLimit, event->percent);
        break;
    case 64:
        if (auto event = decodeProcessorState(data))
        {
            add(event->processor, event->parked ? ProcessorEventKind::Parked : ProcessorEventKind::Unparked);
            add(event->processor, ProcessorEventKind::FirmwareLimit, event->firmwarePercent);
            add(event->processor, ProcessorEventKind::ThermalLimit, event->thermalPercent);
        }
        break;
    default:
        break;
    }
}

SystemState SystemEvents::take(int64_t frequency, uint32_t cpus)
{
    std::vector<ProcessorSpeed*> last(cpus);
    state_.speeds.reserve(speeds_.size());              // `last` points into it: it must not move
    std::ranges::stable_sort(speeds_, {}, &Speed::time);
    for (const auto& [time, cpu, event] : speeds_)
    {
        if (cpu >= cpus) continue;
        const int64_t length = (int64_t)((double)event.length / 1e7 * (double)frequency);
        ProcessorSpeed next{ std::max<int64_t>(0, time - length), time, cpu, event.percent };
        // The end of one period and the start of the next never match exactly.
        if (ProcessorSpeed* before = last[cpu]; before && next.t0 < before->t1) next.t0 = before->t1;
        if (ProcessorSpeed* before = last[cpu]; before && before->percent == next.percent && next.t0 - before->t1 <= length) before->t1 = time;
        else last[cpu] = &state_.speeds.emplace_back(next);
    }
    speeds_.clear();
    std::ranges::stable_sort(state_.speeds, {}, &ProcessorSpeed::t0);
    std::ranges::stable_sort(state_.processMemory, {}, &ProcessMemoryReading::time);
    // A snapshot has the events of two sessions, one after the other.
    std::ranges::stable_sort(state_.memory, {}, &MemoryReading::time);
    std::ranges::stable_sort(state_.videoMemory, {}, &VideoMemoryReading::time);
    std::ranges::stable_sort(state_.processors, {}, &ProcessorEvent::time);
    return std::move(state_);
}
}

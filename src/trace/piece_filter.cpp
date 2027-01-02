#include "trace/piece_filter.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "trace/environment_event.h"
#include "trace/image_map.h"
#include "trace/kernel_events.h"
#include "trace/managed_code.h"
#include "trace/payload_reader.h"
#include "trace/focus_events.h"
#include "trace/priority_events.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string_view>

namespace kprof
{
namespace
{
// State that lasts, such as who had each CPU or which packets were in the graphics card, needs events from before the stretch.
constexpr double kLeadSeconds = 1;
// The log of the graphics card comes in blocks that tell about a good while before, and its readings are few.
constexpr double kLogSeconds = 5;

// Opcodes of the file system calls that carry a text.
constexpr uint16_t kOpen = 64, kList = 72;
// Where each event has its text.
constexpr size_t kOpenPath = 8 + 8 + 4 + 3 * 4, kListText = 3 * 8 + 4 * 4;
constexpr size_t kThreadName = 2 * 4 + 7 * 8 + 4 + 4, kImagePath = 8 + 8 + 4 * 4 + 8 + 16, kTaskName = 4 + 3;

template <class T> void put(std::span<uint8_t> bytes, size_t offset, T value) { memcpy(bytes.data() + offset, &value, sizeof(value)); }

void addWide(std::vector<uint8_t>& data, const std::wstring& text)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.c_str());
    data.insert(data.end(), bytes, bytes + (text.size() + 1) * sizeof(wchar_t));
}

std::vector<uint64_t> sorted(const std::unordered_set<uint64_t>& values)
{
    std::vector<uint64_t> list(values.begin(), values.end());
    std::ranges::sort(list);
    return list;
}
}

Mentions::Mentions(const Piece& piece, std::span<const uint32_t> programs) : t0_(piece.t0), t1_(piece.t1), programs_(programs.begin(), programs.end())
{
    programs_.insert({ 0, kSystemProcess });
}

void Mentions::onEvent(const RawEvent& event)
{
    if (!event.kernel) return;
    const EventKind kind = classifyEvent(event.provider, (uint8_t)event.id).kind;
    if (kind == EventKind::Stack)
    {
        const auto stack = decodeStack(event.data, room_);
        if (!stack || stack->time < t0_ || stack->time > t1_ || !program(stack->pid)) return;
        for (uint64_t address : stack->addresses)
            if (!isKernelAddress(address)) stackAddresses_[stack->pid].insert(address);
        return;
    }
    if (kind == EventKind::Thread)
    {
        if (const auto thread = decodeThread(event.data, event.version); thread && program(thread->pid)) threads_.insert(thread->tid);
        return;
    }
    if (event.time < t0_ || event.time > t1_) return;
    switch (kind)
    {
    case EventKind::Sample:
        if (const auto sample = decodeSample(event.data)) sampleAddresses_.insert(sample->ip), moments_.insert(event.time);
        break;
    case EventKind::ReadyThread:
        // A timer or a driver can wake a thread in the middle of any program, and only the stack of that event says which one it was.
        if (const auto ready = decodeReadyThread(event.data)) wakes_.emplace_back(ready->tid, event.time);
        break;
    case EventKind::CounterSample:
        if (const auto sample = decodeCounterSample(event.data)) sampleAddresses_.insert(sample->ip);
        break;
    case EventKind::DiskRead:
    case EventKind::DiskWrite:
        if (const auto disk = decodeDisk(event.data)) files_.insert(disk->file);
        break;
    case EventKind::HardFault:
        if (const auto fault = decodeHardFault(event.data)) files_.insert(fault->file);
        break;
    case EventKind::FileCallStart:
        if (const auto call = decodeFileCall(event.data, (uint8_t)event.id)) calls_.push_back({ call->tid, call->irp, call->key });
        break;
    default:
        break;
    }
}

void Mentions::finish()
{
    for (const Call& call : calls_)
        if (threads_.contains(call.tid)) irps_.insert(call.irp), files_.insert(call.key);
    calls_ = {};
    for (const auto& [tid, time] : wakes_)
        if (threads_.contains(tid)) moments_.insert(time);
    wakes_ = {};
    for (const auto& [pid, addresses] : stackAddresses_) sortedStackAddresses_[pid] = sorted(addresses);
    stackAddresses_.clear();
    sortedSampleAddresses_ = sorted(sampleAddresses_);
    sampleAddresses_.clear();
}

bool Mentions::code(uint32_t pid, uint64_t from, uint64_t size) const
{
    const auto inside = [&](const std::vector<uint64_t>& addresses) {
        const auto next = std::ranges::lower_bound(addresses, from);
        return next != addresses.end() && *next - from <= size;     // a return address can be the one right after the end
    };
    const auto own = sortedStackAddresses_.find(pid);
    return inside(sortedSampleAddresses_) || (own != sortedStackAddresses_.end() && inside(own->second));
}

struct Copier::Wanted { GUID provider; std::initializer_list<uint16_t> ids; When when; };
// A closed list: only events that this program records and reads, because nobody can tell what is in the others. None of them has
// any text, except those that takeOther covers. Kernel events are chosen in takeKernel.
const Copier::Wanted Copier::kWanted[] = {
    { source::DxgKrnl, { 27, 28, 29, 30, 31, 32, 422, 423, 424, 250, 110, 366, 367, 370 }, When::Always },
    { source::DxgKrnl, { 432 }, When::Log },
    { source::DxgKrnl, { 166, 501, 168, 171, 172, 215, 184, 116, 259, 386, 252, 266, 17, 273, 382, 178, 244, 180, 175, 177, 450, 451, 297, 300, 338, 339 }, When::Lead },
    { source::Win32k, { 201, 301 }, When::Lead },
    { source::Win32k, { kFocusChangeId }, When::Stretch },
    { source::DwmCore, { 15, 196, 64, 69, 70, 101 }, When::Lead },
    { source::Dxgi, { 42, 43, 55, 56 }, When::Lead },
    { source::D3D9, { 1, 2 }, When::Lead },
    { source::Direct3D12, { 155, 156, 157, 158, 159, 160, 161, 162, 163 }, When::Lead },
    { source::NvidiaDisplay, { 1 }, When::Lead },
    { source::FrameTypes, { 1, 2 }, When::Lead },
    { source::GameMarkers, { 0 }, When::Lead },
    { source::ProcessorPower, { 14, 15, 47, 48, 64 }, When::Always },
    { source::ProcessorPower, { 12 }, When::Lead },
    { source::KernelMemory, { 1 }, When::Log },
    { source::Audio, { 33, 44, 160 }, When::Lead },
    { source::OwnGraphics, { 1 }, When::Always },
    { source::OwnGpu, { 1 }, When::Log },
    { source::OwnMarks, { 1 }, When::Stretch },
    { source::KernelProcess, { kPriorityChangeId }, When::Stretch },
    { source::Multimedia, { kMultimediaJoinId, kMultimediaLeaveId }, When::Always },        // a thread that had joined is still in
    { source::OwnEnvironment, { 1, 2, 3 }, When::Always },
    { source::OwnNetwork, { 1 }, When::Always },        // these two tell about the time before them: batch() cuts them to the stretch
    { source::OwnInput, { 1 }, When::Always },
    { source::DotNet, { 143, 144 }, When::Always },
    { source::DotNetRundown, { 143, 144 }, When::Always },
};

Copier::Copier(const Piece& piece, const PrivateText& texts, const Mentions& mentions, int64_t frequency)
    : texts_(texts), mentions_(mentions), t0_(piece.t0), t1_(piece.t1), lead_((int64_t)(kLeadSeconds * (double)frequency)), log_((int64_t)(kLogSeconds * (double)frequency))
{
}

bool Copier::in(int64_t time, When when) const
{
    switch (when)
    {
    case When::Stretch: return time >= t0_ && time <= t1_;
    case When::Lead: return time >= t0_ - lead_ && time <= t1_;
    case When::Log: return time >= t0_ - log_ && time <= t1_ + log_;
    case When::Always: return true;
    }
    return false;
}

std::span<const uint8_t> Copier::bad()
{
    ++unreadable_;
    return {};
}

std::span<const uint8_t> Copier::takeKernel(const RawEvent& event)
{
    const auto keepIf = [&](bool kept) { return kept ? event.bytes : std::span<uint8_t>(); };
    switch (classifyEvent(event.provider, (uint8_t)event.id).kind)
    {
    case EventKind::Other: return {};
    case EventKind::Process: return event.plain ? process(event) : bad();
    case EventKind::Thread: return event.plain ? wideAt(event, kThreadName, [&](std::wstring& name) { texts_.cover(name); }) : bad();
    case EventKind::Image: return event.plain ? image(event) : bad();
    case EventKind::FileName:
        if (event.data.size() < sizeof(uint64_t)) return bad();
        if (!mentions_.file(Reader(event.data).get<uint64_t>())) return {};
        return event.plain ? wideAt(event, sizeof(uint64_t), [&](std::wstring& path) { texts_.coverFile(path); }) : bad();
    case EventKind::SampleInterval:
    case EventKind::CounterNames:
    case EventKind::CounterStatus: return event.bytes;
    case EventKind::Stack:
    {
        Reader read(event.data);
        const auto time = read.get<int64_t>();
        const auto pid = read.get<uint32_t>();
        read.skip(4);
        const auto leaf = read.get<uint64_t>();
        // Of other programs only the kernel part: a driver that ran in the middle of any of them can be behind a slow frame.
        return keepIf(in(time, When::Stretch) && (mentions_.program(pid) || (isKernelAddress(leaf) && mentions_.moment(time))));
    }
    case EventKind::ContextSwitch:
    case EventKind::DiskReadStart:
    case EventKind::DiskWriteStart:
    case EventKind::DiskFlushStart:
    case EventKind::ProcessMemory: return keepIf(in(event.time, When::Lead));
    case EventKind::FileCallStart:
    {
        if (!in(event.time, When::Stretch)) return {};
        const auto call = decodeFileCall(event.data, (uint8_t)event.id);
        if (!call) return bad();
        if (!mentions_.thread(call->tid)) return {};
        if (event.id == kOpen) return event.plain ? wideAt(event, kOpenPath, [&](std::wstring& path) { texts_.coverFile(path); }) : bad();
        // The pattern that was searched for in a folder can be the name of a file: it is left empty.
        if (event.id == kList) return event.plain && event.data.size() >= kListText ? resized(event, event.data.first(kListText), sizeof(wchar_t)) : bad();
        return event.bytes;
    }
    case EventKind::FileCallEnd: return keepIf(in(event.time, When::Stretch) && mentions_.call(Reader(event.data).get<uint64_t>()));
    default: return keepIf(in(event.time, When::Stretch));
    }
}

std::span<const uint8_t> Copier::takeOther(const RawEvent& event)
{
    const auto wanted = std::ranges::find_if(kWanted, [&](const Wanted& w) { return w.provider == event.provider && std::ranges::contains(w.ids, event.id); });
    if (wanted == std::end(kWanted) || !in(event.time, wanted->when)) return {};
    if (!event.plain) return bad();
    if (event.provider == source::GameMarkers)
    {
        // All the events of this provider have the same id: their name is in the schema, and only these two are known.
        const std::string_view schema(reinterpret_cast<const char*>(event.schema.data()), event.schema.size());
        return schema.contains("PCLStatsEvent") || schema.contains("ReflexStatsEvent") ? event.bytes : std::span<uint8_t>();
    }
    if (isEnvironmentEvent(event.provider, event.id)) return environment(event);
    if (isServicesEvent(event.provider, event.id)) return services(event);
    if (event.provider == source::KernelProcess)
    {
        const auto change = decodePriorityChange(event.data);
        return !change ? bad() : mentions_.program(change->pid) ? event.bytes : std::span<uint8_t>();
    }
    if (event.provider == source::Multimedia) return multimedia(event);
    if (event.provider == source::Win32k && event.id == kFocusChangeId)
    {
        // When the user goes from one program to another is nobody else's business, unless one of them is the game.
        const auto change = decodeFocusChange(event.data, event.time);
        return !change ? bad() : (change->before && mentions_.program(change->before)) || (change->now && mentions_.program(change->now)) ? event.bytes : std::span<uint8_t>();
    }
    if (event.provider == source::OwnNetwork || event.provider == source::OwnInput) return batch(event);
    if (event.provider == source::DotNet || event.provider == source::DotNetRundown) return managed(event);
    return event.bytes;
}

// The event with other data, followed by some zeros.
std::span<const uint8_t> Copier::resized(const RawEvent& event, std::span<const uint8_t> data, size_t zeros)
{
    const size_t head = event.bytes.size() - event.data.size();
    if (head + data.size() + zeros > UINT16_MAX) return bad();
    out_.assign(event.bytes.begin(), event.bytes.begin() + (ptrdiff_t)head);
    out_.insert(out_.end(), data.begin(), data.end());
    out_.resize(out_.size() + zeros);
    setRawSize(out_, event.kernel);
    return out_;
}

// Changes the UTF-16 text that starts at `offset`. Whatever comes after it is unknown, so it is left out.
template <class Change> std::span<const uint8_t> Copier::wideAt(const RawEvent& event, size_t offset, Change change)
{
    if (event.data.size() < offset) return bad();
    std::wstring text = Reader(event.data.subspan(offset)).wide();
    change(text);
    std::vector<uint8_t> data(event.data.begin(), event.data.begin() + (ptrdiff_t)offset);
    addWide(data, text);
    return resized(event, data);
}

// Leaves out the account, the command line and the names of the package and of the application.
std::span<const uint8_t> Copier::process(const RawEvent& event)
{
    if (event.version < 3) return bad();
    const size_t account = 8 + 4 * 4 + 8 + (event.version >= 4 ? 4 : 0);
    Reader in(event.data);
    in.skip(account);
    in.skipAccount();
    if (!in.ok()) return bad();
    const std::string name = in.ansi();
    std::vector<uint8_t> data(event.data.begin(), event.data.begin() + (ptrdiff_t)account);
    data.resize(data.size() + sizeof(uint32_t));                // no account
    data.insert(data.end(), name.begin(), name.end());
    const size_t texts = event.version >= 4 ? 3 : 1;            // empty ones: command line, package and application
    return resized(event, data, 1 + texts * sizeof(wchar_t));
}

std::span<const uint8_t> Copier::image(const RawEvent& event)
{
    const auto decoded = decodeImage(event.data);
    if (!decoded) return bad();
    if (!mentions_.program(decoded->pid) && !mentions_.code(decoded->pid, decoded->base, decoded->size)) return {};
    return wideAt(event, kImagePath, [&](std::wstring& path) { texts_.coverFile(path, true); });
}

std::span<const uint8_t> Copier::environment(const RawEvent& event)
{
    std::wstring text = widen({ reinterpret_cast<const char*>(event.data.data()), event.data.size() });
    for (size_t from = 0; from < text.size();)
    {
        const size_t to = std::min(text.find(L'\n', from), text.size()), value = std::min(text.find(L'=', from), to);
        std::wstring covered = text.substr(value, to - value);
        texts_.cover(covered);
        text.replace(value, to - value, covered);
        from = to + 1;
    }
    const std::string back = narrow(text);
    return resized(event, { reinterpret_cast<const uint8_t*>(back.data()), back.size() });
}

// Only the lines of the programs that are kept: the rest would say what else the PC has installed.
std::span<const uint8_t> Copier::services(const RawEvent& event)
{
    std::string kept;
    for (const ServiceEntry& service : decodeServices(event.data))
    {
        if (!mentions_.program(service.pid)) continue;
        std::wstring name = widen(service.name);
        texts_.cover(name);
        kept += std::to_string(service.pid) + " " + narrow(name) + "\n";
    }
    if (kept.empty()) return {};
    return resized(event, { reinterpret_cast<const uint8_t*>(kept.data()), kept.size() });
}

std::span<const uint8_t> Copier::multimedia(const RawEvent& event)
{
    const auto joined = event.id == kMultimediaJoinId ? decodeMultimediaJoin(event.data) : decodeMultimediaLeave(event.data);
    if (!joined) return bad();
    if (!mentions_.thread(joined->tid)) return {};
    return event.id == kMultimediaJoinId ? wideAt(event, kTaskName, [&](std::wstring& task) { texts_.cover(task); }) : event.bytes;
}

// The batches of the network and of the input have the same layout: from when, until when, how many events were lost, how many
// slices follow, and the slices. A slice of the network starts with its time; in one of the input it is the second field.
std::span<const uint8_t> Copier::batch(const RawEvent& event)
{
    constexpr size_t kHeader = 24, kSlice = 24;
    Reader in(event.data);
    const int64_t from = in.get<int64_t>(), until = in.get<int64_t>();
    const uint32_t lost = in.get<uint32_t>(), count = in.get<uint32_t>();
    if (!in.ok() || in.left() / kSlice < count) return bad();
    const int64_t first = std::max(from, t0_), last = std::min(until, t1_);
    if (first > last) return {};
    std::vector<uint8_t> data(kHeader);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const Payload slice = in.rest().subspan(i * kSlice, kSlice);
        const int64_t time = Reader(event.provider == source::OwnInput ? slice.subspan(sizeof(int64_t)) : slice).get<int64_t>();
        if (time < first || time > last) continue;
        data.insert(data.end(), slice.begin(), slice.end());
        ++kept;
    }
    put(data, 0, first);
    put(data, 8, last);
    put(data, 16, lost);
    put(data, 20, kept);
    return resized(event, data);
}

std::span<const uint8_t> Copier::managed(const RawEvent& event)
{
    const auto method = decodeManagedMethod(event.data);
    if (!method || !mentions_.code(event.pid, method->start, method->size)) return {};
    // Three texts in a row: the type, the name and the parameters.
    constexpr size_t kTexts = 3 * 8 + 3 * 4;
    Reader in(event.data.subspan(kTexts));
    std::vector<uint8_t> data(event.data.begin(), event.data.begin() + kTexts);
    for (int i = 0; i < 3; ++i)
    {
        std::wstring text = in.wide();
        texts_.cover(text);
        addWide(data, text);
    }
    // Then only numbers: which copy of the runtime it is. Anything longer is unknown.
    const Payload rest = in.rest();
    if (rest.size() <= 2 * sizeof(uint64_t)) data.insert(data.end(), rest.begin(), rest.end());
    return resized(event, data);
}
}

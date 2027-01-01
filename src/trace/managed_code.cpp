#include "trace/managed_code.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "trace/clean_text.h"
#include "trace/image_map.h"
#include "trace/payload_reader.h"

#include <algorithm>
#include <climits>
#include <string_view>

namespace kprof
{
namespace
{
constexpr USHORT kNamedLoad = 143, kNamedUnload = 144;      // the rundown provider uses the same two
constexpr size_t kMaxName = 1024;                           // bytes of each part
constexpr uint32_t kMaxSize = 64u << 20;                    // bytes of a function: far above any real one
constexpr size_t kMaxPlaces = 1u << 22;
// Different starts to check for one address. Only a file made on purpose has so many functions on top of each other.
constexpr int kMaxOverlaps = 1024;
constexpr int64_t kGracesPerSecond = 100;                   // .NET announces a function slightly after other threads can run it
}

std::optional<ManagedMethod> decodeManagedMethod(Payload data)
{
    Reader r(data);
    ManagedMethod method;
    r.skip(2 * sizeof(uint64_t));           // identifiers of the method and of its module
    method.start = r.get<uint64_t>();
    method.size = r.get<uint32_t>();
    r.skip(2 * sizeof(uint32_t));           // token and flags
    if (!r.ok() || !method.start || !method.size || method.size > kMaxSize || isKernelAddress(method.start) || isKernelAddress(method.start + method.size)) return {};
    const std::string type = cleanText(narrow(r.wide()), kMaxName);
    method.name = cleanText(narrow(r.wide()), kMaxName);
    if (method.name.empty()) return {};
    // The helpers of the runtime itself have no type, and .NET writes this word instead.
    if (!type.empty() && type != "NULL") method.name = type + "." + method.name;
    return method;
}

void ManagedCode::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const bool list = header.ProviderId == source::DotNetRundown;
    if (!list && header.ProviderId != source::DotNet) return;
    if (header.EventDescriptor.Id != kNamedLoad && header.EventDescriptor.Id != kNamedUnload) return;
    const auto method = decodeManagedMethod({ static_cast<const uint8_t*>(record.UserData), record.UserDataLength });
    if (!method) return;
    if (list) listed(header.ProcessId, *method);
    else if (header.EventDescriptor.Id == kNamedLoad) load(header.ProcessId, *method, header.TimeStamp.QuadPart);
    else unload(header.ProcessId, *method, header.TimeStamp.QuadPart);
}

ManagedCode::Place* ManagedCode::latestOf(Space& space, uint64_t start)
{
    const auto found = space.latest.find(start);
    return found == space.latest.end() ? nullptr : &space.places[found->second];
}

ManagedCode::Place* ManagedCode::add(uint32_t pid, const ManagedMethod& method, int64_t t0)
{
    Space& space = spaces_[pid];
    if (space.places.size() >= kMaxPlaces) return nullptr;
    const auto [id, isNew] = nameIds_.try_emplace(method.name, (uint32_t)names_.size());
    if (isNew) names_.push_back(method.name);
    space.latest[method.start] = space.places.size();
    return &space.places.emplace_back(Place{ method.start, method.start + method.size, t0, INT64_MAX, id->second, 0 });
}

void ManagedCode::load(uint32_t pid, const ManagedMethod& method, int64_t time)
{
    // If the previous one is still there, its unload event was lost.
    if (Place* previous = latestOf(spaces_[pid], method.start)) previous->t1 = std::min(previous->t1, time);
    add(pid, method, time);
}

void ManagedCode::unload(uint32_t pid, const ManagedMethod& method, int64_t time)
{
    Space& space = spaces_[pid];
    Place* place = latestOf(space, method.start);
    if (!place || place->t1 != INT64_MAX) place = add(pid, method, place ? place->t1 : space.born);
    if (place) place->t1 = time;
}

void ManagedCode::listed(uint32_t pid, const ManagedMethod& method)
{
    Space& space = spaces_[pid];
    const Place* previous = latestOf(space, method.start);
    if (!previous || previous->t1 != INT64_MAX) add(pid, method, previous ? previous->t1 : space.born);
}

void ManagedCode::unloadAll(uint32_t pid, int64_t time)
{
    const auto found = spaces_.find(pid);
    if (found == spaces_.end()) return;
    Space& space = found->second;
    for (const auto& [start, index] : space.latest) space.places[index].t1 = std::min(space.places[index].t1, time);
    space.latest.clear();
    space.born = time;
}

void ManagedCode::finish(int64_t frequency)
{
    grace_ = std::max<int64_t>(frequency / kGracesPerSecond, 0);
    for (auto& [pid, space] : spaces_)
    {
        std::ranges::stable_sort(space.places, [](const Place& a, const Place& b) { return a.start != b.start ? a.start < b.start : a.t0 < b.t0; });
        uint64_t reach = 0;
        for (Place& place : space.places) place.reach = reach = std::max(reach, place.end);
        space.latest = {};
    }
    nameIds_ = {};
}

std::optional<uint32_t> ManagedCode::find(uint32_t pid, uint64_t address, int64_t time, bool& permanent) const
{
    permanent = true;
    const auto space = spaces_.find(pid);
    if (space == spaces_.end()) return {};
    const std::vector<Place>& places = space->second.places;
    const Place* best = nullptr, * soon = nullptr;      // `soon`: announced within grace_ after `time`, used if there is no best
    size_t candidates = 0;
    auto next = std::ranges::upper_bound(places, address, {}, &Place::start);
    for (int starts = 0; next != places.begin() && std::prev(next)->reach > address && starts < kMaxOverlaps; ++starts)
    {
        // One start can have been used thousands of times: search for the last one by then instead of going through them all.
        const auto first = std::ranges::lower_bound(places.begin(), next, std::prev(next)->start, {}, &Place::start);
        const auto after = std::ranges::upper_bound(first, next, time, {}, &Place::t0);
        candidates += (size_t)(next - first);
        if (after != first)
            if (const Place& place = *std::prev(after); address < place.end && time <= place.t1 && (!best || place.t0 > best->t0)) best = &place;
        if (after != next && address < after->end && (uint64_t)after->t0 - (uint64_t)time <= (uint64_t)grace_ && (!soon || after->t0 < soon->t0)) soon = &*after;
        next = first;
    }
    if (!best) best = soon;
    permanent = !candidates || (candidates == 1 && best && best->t1 == INT64_MAX);
    return best ? std::optional(best->name) : std::nullopt;
}
}

#include "capture/graphics_watch.h"
#include "base/event_sources.h"
#include "capture/session_names.h"

#include <evntprov.h>
#include <algorithm>
#include <ranges>

namespace kprof
{
namespace
{
constexpr size_t kMostObjects = 50'000;

// The events of each kind of object, and where they have its identifier. trace/graphics_state.cpp reads them back.
struct Kind { USHORT opened, closed, listed; size_t offset, size; };
constexpr Kind kKinds[] = {     // in the order in which they have to be written
    { 27, 28, 29, 20, 8 },      // devices
    { 30, 31, 32, 40, 8 },      // contexts
    { 422, 423, 424, 16, 8 },   // hardware queues
    { 0, 0, 250, 0, 12 },       // what each engine is for
    { 0, 0, 110, 0, 0 },        // the identifiers of each card: the whole event
};
}

void GraphicsObjects::hear(const GraphicsStateHeader& header, std::span<const std::byte> payload)
{
    for (const auto [i, kind] : std::views::enumerate(kKinds))
    {
        if (!header.id || (header.id != kind.opened && header.id != kind.closed && header.id != kind.listed)) continue;
        const size_t size = kind.size ? kind.size : payload.size();
        if (payload.size() < kind.offset + size) return;
        const auto id = payload.subspan(kind.offset, size);
        const std::pair key((int)i, std::string(reinterpret_cast<const char*>(id.data()), id.size()));
        if (header.id == kind.closed) events_.erase(key);
        // An event of the list comes from the process that asked for it, so that of the opening is better: it says whose the object is.
        else if (const bool known = events_.contains(key); header.id == kind.opened || !known)
        {
            if (known || events_.size() < kMostObjects) events_[key] = { header, { payload.begin(), payload.end() } };
            else complete_ = false;
        }
        return;
    }
}

std::vector<GraphicsObjects::Event> GraphicsObjects::all() const
{
    std::vector<Event> all;
    for (const auto& [key, event] : events_) all.push_back(event);
    return all;
}

GraphicsWatch::GraphicsWatch() : PrivateListener(kGraphicsSessionName, source::OwnGraphics) {}

Result<std::unique_ptr<GraphicsWatch>> GraphicsWatch::start()
{
    std::unique_ptr<GraphicsWatch> watch(new GraphicsWatch);
    const EventProvider source = graphicsObjectsProvider();
    if (auto opened = watch->open(0, source).and_then([&] { return watch->askForState(source); }); !opened) return std::unexpected(opened.error());
    return watch;
}

void GraphicsWatch::hear(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    std::scoped_lock lock(mutex_);
    objects_.hear({ .id = header.EventDescriptor.Id, .version = header.EventDescriptor.Version, .pid = header.ProcessId },
        { static_cast<const std::byte*>(record.UserData), record.UserDataLength });
}

bool GraphicsWatch::copyTo(TRACEHANDLE session)
{
    if (!catchUp()) return false;
    std::vector<GraphicsObjects::Event> events;
    {
        std::scoped_lock lock(mutex_);
        if (!objects_.complete()) return false;
        events = objects_.all();
    }
    if (events.empty() || lost_.total() || !writeInto(session)) return false;
    for (GraphicsObjects::Event& event : events)
    {
        EVENT_DATA_DESCRIPTOR data[2];
        EventDataDescCreate(&data[0], &event.header, sizeof(event.header));
        EventDataDescCreate(&data[1], event.payload.data(), (ULONG)event.payload.size());
        if (!send(data)) return false;
    }
    return true;
}
}

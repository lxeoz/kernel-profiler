#include "capture/input_meter.h"
#include "base/clock.h"
#include "base/event_sources.h"
#include "capture/session_names.h"

#include <evntprov.h>
#include <algorithm>
#include <cstring>
#include <utility>

namespace kprof
{
namespace
{
constexpr USHORT kSeen = 63, kRead = 73, kInjected = 82;    // a program picks up a message, Windows reads a device, a program moves the mouse
constexpr USHORT kEvents[] = { kSeen, kRead, kInjected };
constexpr EventProvider kProvider{ L"Win32k", source::Win32k, TRACE_LEVEL_INFORMATION, 0xC00000, kEvents };
constexpr uint32_t kMouse = 0;                  // a type of device
}

const EventProvider& inputProvider() { return kProvider; }

void InputPairs::onRead(int64_t time, uint32_t device)
{
    if (device == kMouse) lastMouse_ = time;
    else lastMouse_.reset();
}

void InputPairs::onSeen(int64_t time, uint32_t pid)
{
    if (!lastMouse_ || *lastMouse_ > time) return;
    // A program picks up several messages for each reading: only the first one counts.
    const auto [last, isNew] = reported_.try_emplace(pid, *lastMouse_);
    if (!isNew && last->second >= *lastMouse_) return;
    last->second = *lastMouse_;
    // A fast mouse is read thousands of times per second: only the last movement of each millisecond is kept.
    for (auto it = slices_.rbegin(); it != slices_.rend() && time - it->seen < millisecond_; ++it)
        if (it->pid == pid && it->seen / millisecond_ == time / millisecond_)
        {
            it->read = *lastMouse_, it->seen = time;
            return;
        }
    slices_.push_back({ *lastMouse_, time, pid });
}

std::vector<InputSlice> InputPairs::take() { return std::exchange(slices_, {}); }

InputMeter::InputMeter() : PrivateListener(kInputSessionName, source::OwnInput), pairs_(ticksPerSecond()) {}

Result<std::unique_ptr<InputMeter>> InputMeter::start(TRACEHANDLE recording)
{
    std::unique_ptr<InputMeter> meter(new InputMeter);
    if (auto opened = meter->open(recording, kProvider); !opened) return std::unexpected(opened.error());
    return meter;
}

void InputMeter::hear(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    const int64_t time = header.TimeStamp.QuadPart;
    // The event of a picked up message also says which message and which key. That is never read.
    if (header.EventDescriptor.Id == kSeen) return pairs_.onSeen(time, header.ProcessId);
    if (header.EventDescriptor.Id == kInjected) return pairs_.onRead(time, kMouse);
    uint32_t device = 0;
    if (header.EventDescriptor.Id != kRead || record.UserDataLength < sizeof(device)) return;
    memcpy(&device, record.UserData, sizeof(device));
    pairs_.onRead(time, device);
}

void InputMeter::write(int64_t until)
{
    const std::vector<InputSlice> slices = pairs_.take();
    std::span<const InputSlice> left(slices);
    until = std::max(until, written_);
    do
    {
        const auto part = left.first(std::min(left.size(), kInputsPerBatch));
        left = left.subspan(part.size());
        const int64_t end = left.empty() ? until : std::clamp(left.front().seen, written_, until);
        InputBatchHeader header{ written_, end, lost_.total(), (uint32_t)part.size() };
        for (const InputSlice& slice : part) header.from = std::min(header.from, slice.seen), header.until = std::max(header.until, slice.seen);
        EVENT_DATA_DESCRIPTOR data[2];
        EventDataDescCreate(&data[0], &header, sizeof(header));
        EventDataDescCreate(&data[1], part.data(), (ULONG)part.size_bytes());
        send(std::span(data).first(part.empty() ? 1 : 2));
        written_ = end;
    } while (!left.empty());
}
}

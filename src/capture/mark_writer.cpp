#include "capture/mark_writer.h"
#include "base/event_sources.h"
#include "capture/session_properties.h"

#include <utility>

namespace kprof
{
namespace
{
constexpr EVENT_DESCRIPTOR kMarkEvent = { 1, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };
}

ULONG MarkWriter::open(TRACEHANDLE recording)
{
    if (ULONG s = EventRegister(&source::OwnMarks, nullptr, nullptr, &writer_); s != ERROR_SUCCESS) return s;
    return enableOwnProvider(recording, source::OwnMarks, kMarkEvent.Keyword);
}

bool MarkWriter::write() { return writer_ && EventEnabled(writer_, &kMarkEvent) && EventWrite(writer_, &kMarkEvent, 0, nullptr) == ERROR_SUCCESS; }

void MarkWriter::close() { if (writer_) EventUnregister(std::exchange(writer_, 0)); }
}

#pragma once
#include <windows.h>
#include <evntrace.h>
#include <evntprov.h>

namespace kprof
{
// Writes into a recording that the user noticed something at this moment. The event has no data: its time is enough.
class MarkWriter
{
public:
    MarkWriter() = default;
    MarkWriter(const MarkWriter&) = delete;
    MarkWriter& operator=(const MarkWriter&) = delete;
    ~MarkWriter() { close(); }

    ULONG open(TRACEHANDLE recording);
    bool write();
    void close();

private:
    REGHANDLE writer_ = 0;
};
}

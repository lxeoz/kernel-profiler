#pragma once
#include "base/error.h"
#include "capture/graphics_providers.h"
#include "capture/lost_events.h"

#include <evntcons.h>
#include <evntprov.h>
#include <condition_variable>
#include <mutex>
#include <span>
#include <thread>

namespace kprof
{
// For events that must not go to a recording as they are, because they say too much. A helper session delivers them to this
// program, only in memory. The derived class keeps what is harmless and writes it into the recording as its own event.
class PrivateListener
{
public:
    PrivateListener(const PrivateListener&) = delete;
    PrivateListener& operator=(const PrivateListener&) = delete;

    // When it returns true, everything up to now is in the recording. It gives up after a few seconds without an answer from Windows.
    bool catchUp();

protected:
    // `own` is the provider of the events that it writes, used by no other class.
    PrivateListener(const wchar_t* session, const GUID& own);
    // The destructor of the derived class has to call close(): by the time this one runs, hear() and write() are gone.
    ~PrivateListener();

    // recording: 0 to choose later where to write, with writeInto.
    Result<void> open(TRACEHANDLE recording, const EventProvider& source);
    Result<void> writeInto(TRACEHANDLE session) const;
    Result<void> askForState(const EventProvider& source) const;    // makes the provider list what already exists
    void close();                                                   // delivers and writes what is pending

    // On the reading thread, or on the caller's before it starts and after it ends.
    virtual void hear(const EVENT_RECORD& record) = 0;
    virtual void write(int64_t until) = 0;                          // writes what has been heard, which is complete up to `until`
    bool send(std::span<EVENT_DATA_DESCRIPTOR> data);               // writes an event; false if Windows did not take it

    int64_t written_ = 0;
    LostEvents lost_;

private:
    static void WINAPI onEvent(EVENT_RECORD* record);
    static ULONG WINAPI onBuffer(EVENT_TRACE_LOGFILEW* log);
    ULONG openSession();

    const wchar_t* const name_;
    const GUID own_;
    GUID source_{};
    REGHANDLE writer_ = 0;
    TRACEHANDLE session_ = 0;
    TRACEHANDLE reader_ = INVALID_PROCESSTRACE_HANDLE;
    int64_t latest_ = 0;

    uint32_t marksAsked_ = 0;
    std::mutex mutex_;
    std::condition_variable marked_;
    uint32_t marksSeen_ = 0;
    std::jthread thread_;
};
}

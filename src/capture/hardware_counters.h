#pragma once
#include "capture/counter_plan.h"
#include "capture/environment.h"

#include <windows.h>
#include <evntrace.h>

namespace kprof
{
// Counts in an open kernel session: every context switch and every sample carries a reading.
// Windows frees the counters when the session ends. What triggers the samples is system-wide
// instead, and Windows does not tell what it was: the destructor sets it back to the timer, its value
// when Windows starts. If the program is killed, a note in the registry makes the next capture do it.
class CounterCapture
{
public:
    CounterCapture() = default;
    CounterCapture(const CounterCapture&) = delete;
    CounterCapture& operator=(const CounterCapture&) = delete;
    ~CounterCapture();

    static bool leftBehind();               // a capture that was killed changed what is sampled
    static bool recover();                  // puts it back; false if there was nothing to put back or it failed
    // An error is no reason to stop recording: the PC may have no counters, or another program may be using them.
    Result<void> start(TRACEHANDLE session, CounterPlan plan);
    void describe(Environment& environment) const;      // adds nothing if there are none

private:
    ULONG sample(TRACEHANDLE session, const CounterSource& source);

    CounterPlan active_;
    bool sourceChanged_ = false;
};
}

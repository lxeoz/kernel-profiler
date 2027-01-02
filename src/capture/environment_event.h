#pragma once
#include "capture/environment.h"
#include <windows.h>
#include <evntrace.h>
#include <string_view>

namespace kprof
{
// Stores the settings inside the capture itself, as an event of a private provider, so that they
// go with the file to another PC.
ULONG writeEnvironment(TRACEHANDLE session, const Environment& environment);
// Stores which screen the window of each program is on now. A recording does it at its start and at its end: the events of frames that
// go through the Windows desktop do not say which screen they reach.
ULONG writeWindows(TRACEHANDLE session);
// Stores a list of queryServices().
ULONG writeServices(TRACEHANDLE session, std::string_view services);
}

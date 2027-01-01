#pragma once
#include "analysis/network_use.h"

// The wording of the network figures, shared by the console, the window and the HTML report.
namespace kprof
{
// Why there is no traffic to show, for a capture that did not record it.
struct NotRecorded
{
    std::string title, detail;
};
NotRecorded networkNotRecorded(const Trace& trace);

std::string lostTrafficText(const Trace& trace);        // empty if nothing is missing
// To write after "game.exe: ": "nothing arrived for 312 ms once, when a packet usually came every 16.7 ms."
std::string paceText(const Trace& trace, const IncomingPace& pace);
// What this can and cannot say of the lag of a game.
std::string_view gapMeaning();
}

#pragma once
#include "model/trace.h"

#include <string>

// How every text and list calls a process. Process::name is the name of its file, for comparing and searching.
namespace kprof
{
// "game.exe". Windows runs most of its services under the same name, so those say which: "svchost.exe (Windows Update)", or
// "svchost.exe (DHCP Client, Windows Event Log and 2 more)".
std::string processLabel(const Process& process);
std::string processLabelWithPid(const Process& process);        // "game.exe (123)", "svchost.exe (Windows Update, 123)"
}

#pragma once
#include "model/pc.h"
#include "trace/kernel_events.h"

#include <utility>

namespace kprof
{
using EnvironmentList = std::vector<std::pair<std::string, std::string>>;

bool isEnvironmentEvent(const GUID& provider, uint16_t id);
bool isWindowsEvent(const GUID& provider, uint16_t id);         // see decodeWindows
bool isServicesEvent(const GUID& provider, uint16_t id);        // see decodeServices

// Decodes `key=value\n` lines in UTF-8. The text comes from the file and ends up on screen, so its
// size is limited and it goes through cleanText. If a key repeats, the last value takes the place of
// the first.
EnvironmentList decodeEnvironment(Payload data);

// Takes out of the list the entries about the processor, the graphics cards and the screens that are not meant to be read by people.
// What is out of range or does not match the number of `cpus` of the capture is left as unknown.
Pc takePc(EnvironmentList& environment, uint32_t cpus);
// On which screen the window of each program was. The time is left empty, and `process` holds the PID.
std::vector<WindowPlace> decodeWindows(Payload data);

// Which process each of the running services was in.
struct ServiceEntry
{
    uint32_t pid = 0;
    std::string name;
};
std::vector<ServiceEntry> decodeServices(Payload data);
}

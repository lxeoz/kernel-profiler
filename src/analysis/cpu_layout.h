#pragma once
#include "model/trace.h"

#include <optional>
#include <string>

// What each logical CPU is: its kind of core and its L3 cache. The texts are empty on a PC where all of them are alike.
namespace kprof
{
bool severalCoreKinds(const Trace& trace);
bool severalCaches(const Trace& trace);                             // last-level caches; a single processor can have several
std::string coreKindText(const Trace& trace, uint32_t cpu);         // "efficiency core"; empty if they are all the same or it is not known
std::string cacheName(const Trace& trace, uint32_t cpu);            // "L3 cache 2", with its size if they differ; empty like the other
std::string cpuText(const Trace& trace, uint32_t cpu);              // both: "efficiency core, L3 cache 2"

std::string cpuListText(const std::vector<uint32_t>& cpus);        // in order: "0-5, 12-17"

// A short version for the name of a lane: "CPU 12" and "efficiency"; with several caches too, "CPU 12, efficiency" and "L3 2".
struct CpuLabel { std::string name, detail; };
CpuLabel cpuLabel(const Trace& trace, uint32_t cpu);

// "CPUs 0-11: performance cores; CPUs 12-19: efficiency cores". Empty if there is only one kind.
std::string coreKindsText(const Trace& trace);
std::string cachesText(const Trace& trace);

// The speed that Windows counts percentages from. A capture without the speed of each CPU only has that of CPU 0; for the
// others it is known only if they are the same kind of core.
std::optional<uint32_t> normalMhz(const Trace& trace, uint32_t cpu);
std::optional<uint32_t> normalMhz(const Trace& trace);              // if it is the same for all
}

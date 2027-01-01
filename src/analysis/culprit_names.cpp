#include "analysis/culprit_names.h"
#include "analysis/formatters.h"
#include "analysis/known_software.h"
#include "base/text.h"

#include <format>

namespace kprof
{
namespace
{
std::string processLabel(const Trace& trace, uint32_t process)
{
    if (process >= trace.processes.size()) return "an unknown program";
    return std::format("{} ({})", trace.processes[process].name, trace.processes[process].pid);
}
}

std::string otherProcess(const Trace& trace, uint32_t home, uint32_t process)
{
    // Two programs with the same name are easily confused.
    const bool sameName = home < trace.processes.size() && process < trace.processes.size() && equalsNoCase(trace.processes[home].name, trace.processes[process].name);
    return (sameName ? "another " : "") + processLabel(trace, process);
}

bool isKnownThread(const Trace& trace, uint32_t thread)
{
    return thread < trace.threads.size() && trace.threads[thread].tid != UINT32_MAX;
}

std::string threadLabel(const Trace& trace, uint32_t thread)
{
    const Thread& t = trace.threads[thread];
    return t.name.empty() ? std::to_string(t.tid) : t.name;
}

std::string threadObject(const Trace& trace, uint32_t home, uint32_t thread)
{
    if (!isKnownThread(trace, thread)) return "an unknown thread";
    const uint32_t process = trace.processOf(thread);
    return process == home ? "its thread " + threadLabel(trace, thread)
        : std::format("thread {} of {}", threadLabel(trace, thread), otherProcess(trace, home, process));
}

std::string threadSubject(const Trace& trace, uint32_t home, uint32_t thread, bool startsSentence)
{
    if (!isKnownThread(trace, thread)) return startsSentence ? "An unknown thread" : "an unknown thread";
    const uint32_t process = trace.processOf(thread);
    std::string text = trace.threads[thread].name.empty() ? (startsSentence ? "Thread " : "thread ") + threadLabel(trace, thread) : threadLabel(trace, thread);
    return process == home ? text : text + " of " + otherProcess(trace, home, process);
}

std::string driverTitle(const std::string& routine)
{
    const std::string_view module = moduleOf(routine);
    return module.empty() || routine[0] == '?' ? std::string() : withLabel(module, knownModule(module));
}
}

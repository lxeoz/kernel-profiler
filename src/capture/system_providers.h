#pragma once
#include <windows.h>
#include <evntrace.h>
#include <string>
#include <vector>

namespace kprof
{
// What can slow a game down without any program using the CPU: memory running short, and a processor
// limited by Windows or the firmware. A few events per second.
// Adds to `warnings` what could not be enabled; recording goes on without it.
void enableSystemProviders(TRACEHANDLE session, std::vector<std::string>& warnings);

// When the sound is cut: some 100 events per second for each program that is playing. False if it could not be enabled.
bool enableAudioProvider(TRACEHANDLE session, std::vector<std::string>& warnings);

// Who changes the base priority of a thread, and to what. Usually a few events per second in the whole PC. False if it could not be enabled.
bool enablePriorityChanges(TRACEHANDLE session, std::vector<std::string>& warnings);
// Which threads ask the multimedia scheduler of Windows (MMCSS) for priority, and for what task: a few events when a program opens its
// sound. It cannot list the ones that had already asked. False if it could not be enabled.
bool enableMultimediaThreads(TRACEHANDLE session, std::vector<std::string>& warnings);

// Asks for the processor limits and parked cores that are already in effect.
void captureProcessorState(TRACEHANDLE session, std::vector<std::string>& warnings);
// Only the events of captureProcessorState(), for a session that does not follow the changes.
void enableProcessorState(TRACEHANDLE session, std::vector<std::string>& warnings);
}

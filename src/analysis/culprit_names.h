#pragma once
#include "model/trace.h"

#include <string>

// How the sentences about a slow frame call the programs, threads and drivers behind it. home: the process that
// presents the frames, which is not named again for its own threads.
namespace kprof
{
std::string otherProcess(const Trace& trace, uint32_t home, uint32_t process);      // "game.exe (123)", "another game.exe (456)"
bool isKnownThread(const Trace& trace, uint32_t thread);            // the other functions accept unknown threads, except threadLabel
std::string threadLabel(const Trace& trace, uint32_t thread);       // "lock-holder" or "12504", to go after the word "thread"
std::string threadObject(const Trace& trace, uint32_t home, uint32_t thread);       // "its thread X" or "thread X of other.exe (123)"
// Subject or object of a step of a story: "lock-holder", "Thread 12504", "X of other.exe (123)".
std::string threadSubject(const Trace& trace, uint32_t home, uint32_t thread, bool startsSentence);
// "nvlddmkm.sys (NVIDIA graphics driver)", from the name of one of its routines; empty if it has no module.
std::string driverTitle(const std::string& routine);
}

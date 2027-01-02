#pragma once
#include "model/trace.h"

#include <string>

// How the sentences about a slow frame call the programs, threads and drivers behind it. home: the process that
// presents the frames, which is not named again for its own threads.
namespace kprof
{
std::string otherProcess(const Trace& trace, uint32_t home, uint32_t process);      // "game.exe (123)", "another game.exe (456)"
bool isKnownThread(const Trace& trace, uint32_t thread);            // the other functions accept unknown threads, except threadLabel
// Whose code an unnamed thread runs, by the module with the function that it starts in: "nvwgf2um.dll". Empty if the thread has a
// name, if it is not known, if it is the program itself, or if it is a module that starts threads for anyone.
std::string threadOrigin(const Trace& trace, uint32_t thread);
// "lock-holder", or for one without a name "12504 (nvwgf2um.dll)" or "12504". To go after the word "thread"
std::string threadLabel(const Trace& trace, uint32_t thread);
// Whether it is one of the threads that Windows keeps in the idle process, besides the idle one, to take the place of another
// while the DPC of a driver uses its CPU ("DPC Delegate Thread").
bool isDriverWork(const Trace& trace, uint32_t thread);
std::string threadObject(const Trace& trace, uint32_t home, uint32_t thread);       // "its thread X" or "thread X of other.exe (123)"
// Subject or object of a step of a story: "lock-holder", "Thread 12504", "X of other.exe (123)".
std::string threadSubject(const Trace& trace, uint32_t home, uint32_t thread, bool startsSentence);
// "nvlddmkm.sys (NVIDIA graphics driver)", from the name of one of its routines; empty if it has no module.
std::string driverTitle(const std::string& routine);
}

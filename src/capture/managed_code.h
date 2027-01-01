#pragma once
#include <windows.h>
#include <evntrace.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Records the names of the functions that .NET compiles while a program runs, which are in no file.
namespace kprof
{
// For functions compiled from now on, and for all those of each program that ends.
void enableManagedCode(TRACEHANDLE session, std::vector<std::string>& warnings);

// Asks the running .NET programs for everything that they have compiled, and adds it to a saved capture. bufferKb: the buffer size
// of that capture. It is done after saving because answering takes work, which would show in the capture as work of the game.
// Without .NET programs it does nothing. If the file would exceed `maxBytes`, it is left as it was and a warning is added.
void appendManagedCode(const std::filesystem::path& trace, ULONG bufferKb, uint64_t maxBytes, std::vector<std::string>& warnings);
}

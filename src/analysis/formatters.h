#pragma once
#include "model/trace.h"

#include <cstdint>
#include <string>
#include <string_view>

// Times, counts, shares and names of functions as they are shown everywhere.
namespace kprof
{
std::string timeText(const Trace& trace, int64_t ticks);    // "38.8 ms", "3.25 s"
std::string countText(uint64_t value);                      // "1,204"
std::string countText(uint64_t value, std::string_view one, std::string_view many);     // "1,204 frames"
std::string shareText(double part, double whole);           // "12%", "less than 1%"

// These take the name of a function as FrameNamer gives it: "module!function".
std::string_view moduleOf(std::string_view function);       // empty if it has none
std::string functionText(const std::string& name);          // without the module or the noise of the compiler
bool isNamed(const std::string& function);                  // false for sub_XXXX, missing symbols and the like
// Whether it belongs to the system or the C++ runtime, so it says little about what the program was doing.
bool isSystemFunction(const std::string& name);
}

#pragma once
#include "session/document.h"

namespace kprof
{
// What the driver of an interrupt routine ("module!function") is, in words: from the list of known drivers
// or, for any other, from the description in its own file. Empty if neither has it. It may read the file, so
// call it only from a background calculation.
std::string driverDescription(const Trace& trace, std::string_view routine);
}

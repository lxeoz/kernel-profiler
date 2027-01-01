#pragma once
#include "model/trace.h"

#include <string>

namespace kprof
{
// What an executable or driver says it is and who made it ("NVIDIA Windows Kernel Mode Driver, NVIDIA
// Corporation"), read from its file on this PC. Empty if the file is not here or is not the one that
// was recorded.
std::string describeImage(const Module& module);
}

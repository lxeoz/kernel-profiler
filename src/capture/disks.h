#pragma once
#include "capture/environment.h"

namespace kprof
{
// What the analysis needs to name the disk of an operation and to write the paths of files: "disk_0"
// with its model and its drives, and "drive_C" with the kernel's name for that drive.
Environment queryDisks();
}

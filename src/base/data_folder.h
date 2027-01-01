#pragma once
#include <filesystem>

namespace kprof
{
// Where the program keeps its own files (symbols, settings): the user's local data folder.
std::filesystem::path dataFolder();
}

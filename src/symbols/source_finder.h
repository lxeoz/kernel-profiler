#pragma once
#include "base/error.h"
#include "model/code.h"

#include <filesystem>
#include <span>

namespace kprof
{
// Reads a source file that a PDB mentions. It looks where the compiler found it and, by the end of its
// path, in the folders chosen by the user ("D:\build\game\src\ai.cpp" can be "E:\game\src\ai.cpp").
// If it finds several, it prefers the one with the contents that were compiled. The path in the PDB is
// only followed if it is on a disk of this PC.
Result<SourceText> readSource(const SourceFile& file, std::span<const std::filesystem::path> folders);
}

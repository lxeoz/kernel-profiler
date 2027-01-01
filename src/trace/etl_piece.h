#pragma once
#include "base/error.h"
#include "model/trace.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace kprof
{
struct PieceOptions
{
    Piece piece;                                // what to keep
    // PIDs of the program that it is about, of those it waited for and of those that took the CPU from it. All their modules, call
    // stacks and file system calls are kept; of other programs, only what they did with the CPU, the disks and the graphics card.
    std::vector<uint32_t> programs;
    std::vector<std::wstring> privateWords;     // names of the user and of the PC; those in C:\Users are always covered
    std::wstring programFolder;                 // that of the program, as in the paths of the capture
    std::vector<std::wstring> personalFolders;  // those of the user, besides the ones recognized by their name
    std::function<void(double)> progress;       // 0 to 1
    std::stop_token stop;
};

struct PieceWritten
{
    uint64_t bytes = 0;
    uint64_t events = 0;                        // in the file
    uint64_t unreadable = 0;                    // events left out because they were not as expected
};

// Writes a new trace with one stretch of another, which any tool can open. The original is never written, and the target must not
// exist; after a failure no file is left.
//
// Only events that this program knows how to read are copied, because nobody can tell what is in the others:
// - what happened in the stretch, plus the events from a little before that are needed to know how everything was when it began;
// - the programs, threads and settings of the whole capture, and only the modules, files and .NET functions that are mentioned;
// - call stacks and file system calls only of `programs`. Of the others, only the kernel part of the stacks of samples and of wakes
//   of one of those programs;
// - without the command lines or the accounts of the programs, and with the names of the user and of the PC covered.
// The result is searched for private data before it is accepted.
Result<PieceWritten> writePiece(const std::filesystem::path& source, const std::filesystem::path& target, const PieceOptions& options);

// Fails if a trace has any of the private data that writePiece covers. For a piece that has had something added.
Result<void> checkNothingPrivate(const std::filesystem::path& trace, const PieceOptions& options);

// How a path is written in such a trace. isModule: for a program or a library, whose folders are covered but not its own name.
std::wstring coveredPath(const std::wstring& path, const PieceOptions& options, bool isModule);
}

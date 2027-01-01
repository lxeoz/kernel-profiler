#pragma once
#include "model/code.h"
#include "model/frame_namer.h"
#include <span>

// Which instructions and which lines of a function the samples fell on.
//
// A sample records the address where the CPU was about to continue, so the cost of an instruction
// shows up on the next one to run. This is not corrected, because the offset is unknown.
namespace kprof
{
struct CodeCost
{
    uint32_t self = 0;              // samples in it
    uint32_t total = 0;             // samples in it or in what it called, once per sample
};

struct LineCost
{
    uint32_t file = 0, line = 0;    // file: index into FunctionCode::files
    // Code inlined into the line counts as called by it.
    CodeCost cost;
};

// The same name can belong to several functions (two "static void update()") and, if it was
// inlined, its code is inside others.
struct CodeCopy
{
    Frame start = 0;                // of the function that holds the code
    std::string holder;             // its name; empty if it is the function itself
    CodeCost cost;
};

struct AnnotatedCode
{
    std::vector<CodeCopy> copies;   // with the most samples first; empty if the function was not found
    size_t copy = 0;                // the one described by the fields below
    std::shared_ptr<const FunctionCode> code;       // nullptr if it cannot be shown, with the reason in error
    std::string error;
    std::vector<CodeCost> instructions;             // parallel to FunctionCode::instructions
    std::vector<LineCost> lines;    // by file and line, only those with samples
    CodeCost cost;                  // of the whole function
    size_t samples = 0;             // how many were looked at
    // Samples in the function whose address is not the start of an instruction. If there are any, the
    // code that ran is not the code in the file.
    uint32_t misplaced = 0;

    uint32_t hottest() const;       // instruction with the most samples; kNoIndex if none has any
    const LineCost* lineCost(uint32_t file, uint32_t line) const;
    // Whether the instruction comes from that function (index into FunctionCode::inlined).
    bool cameFrom(uint32_t instruction, uint32_t inlined) const;
};

// copy: CodeCopy::start of the copy to show; by default, the one with the most samples.
AnnotatedCode annotateCode(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, CodeProvider& provider,
    const std::string& function, std::optional<Frame> copy = {}, std::stop_token stop = {});

// How many of the addresses fall on each instruction, whatever was sampled at them.
std::vector<uint32_t> countByInstruction(const FunctionCode& code, std::span<const Frame> addresses);

// Functions whose name is or contains `text`, ignoring case, most expensive first. If any matches
// exactly, only the exact matches are returned.
std::vector<std::string> matchFunctions(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, std::string_view text);
}

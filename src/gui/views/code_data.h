#pragma once
#include "analysis/annotated_code.h"
#include "gui/code_colors.h"
#include "gui/views/functions_scope.h"

// What the Code view shows, calculated off the interface thread.
namespace kprof::gui
{
struct CodeKey
{
    Scope scope;
    std::string function;                   // empty = the most expensive one that has code to show
    std::optional<Frame> copy;              // which of the functions with that name; empty = the hottest one
    std::wstring sourceFolders;
    bool operator==(const CodeKey&) const = default;
};

// A jump inside the function, as an arrow next to the instructions.
struct CodeJump
{
    uint32_t from = 0, to = 0;              // positions in FunctionCode::instructions
    uint8_t lane = 0;                       // 0 = next to the instructions
    uint32_t first() const { return std::min(from, to); }
    uint32_t last() const { return std::max(from, to); }
};
constexpr uint8_t kJumpLanes = 6;           // with more, the arrows are hard to follow
constexpr uint8_t kNoLane = 0xFF;           // only shown when pointed at

struct CodeFile
{
    uint32_t index = 0;                     // into FunctionCode::files
    std::string name;                       // without the folder
    Result<SourceText> text;
    std::vector<CodeColors> colors;         // of each line of the text
    CodeCost cost;                          // the sum of its lines
    uint32_t first = 0, last = 0;           // the lines of the function in this file, from 1
};

struct CodeData
{
    Scope scope;
    std::string function;
    bool chosenHere = false;                // none was asked for, so it is the most expensive one
    AnnotatedCode code;
    CodeKind kind = CodeKind::Unknown;
    std::vector<CodeJump> jumps;
    std::vector<CodeFile> files;            // the one of the function first, then the hottest ones
    std::vector<uint32_t> hottest;          // instructions with samples, sorted by their own ones and then by those in what they call
};
CodeData buildCode(const AnalysisContext& context, const CodeKey& key, std::stop_token stop);

// Whether the instruction comes from that line, directly or through code inlined there.
bool comesFrom(const FunctionCode& code, uint32_t instruction, uint32_t file, uint32_t line);
}

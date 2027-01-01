#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Splits a line of code into keywords, strings, numbers and so on, to color it. It only looks at the text: nothing is parsed.
namespace kprof::gui
{
enum class CodeColor : uint8_t { Plain, Keyword, Type, Function, String, Number, Comment, Directive, Symbol, Register, Jump, Call, Count };

// The text between two pieces has the normal color.
struct CodePiece
{
    uint32_t begin = 0, end = 0;            // in the line, in bytes
    CodeColor color = CodeColor::Plain;
    bool operator==(const CodePiece&) const = default;
};
using CodeColors = std::vector<CodePiece>;

// What a line leaves open for the next one, such as a comment.
struct SourceState
{
    bool comment = false;
    std::string rawEnd;                     // what closes the open raw string; empty = none is open
};
// C, C++ and languages with a similar syntax.
CodeColors colorSource(std::string_view line, SourceState& state);
std::vector<CodeColors> colorSource(const std::vector<std::string>& lines);

// The operands of an instruction: "rcx, [rsp+0x40]".
CodeColors colorOperands(std::string_view operands);
}

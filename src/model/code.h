#pragma once
#include "model/schedule.h"
#include "model/trace.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// The machine code of a function and the source lines it comes from. All addresses are RVAs in its module.
namespace kprof
{
enum class Flow : uint8_t
{
    Next,           // continues with the next instruction
    Branch,         // conditional: jumps or continues
    Jump,
    Call,
    Stop,           // returns, or never continues
};

struct Instruction
{
    uint32_t rva = 0;
    uint8_t length = 1;
    Flow flow = Flow::Next;
    uint32_t target = kNoIndex;     // where it jumps or calls, if the instruction holds the address
    uint32_t data = kNoIndex;       // fixed memory address that it uses, if any
    uint32_t place = kNoIndex;      // index into FunctionCode::places
    std::string text;               // "mov rax, [rcx+0x8]"
    std::string calls;              // "module!function" of the target outside this function, if known
};

// A line of source. Inlined code has the line of the function it came from and, as caller, the place where it was inlined.
struct SourcePlace
{
    uint32_t file = kNoIndex;       // index into FunctionCode::files
    uint32_t line = 0;              // from 1
    uint32_t caller = kNoIndex;     // index into FunctionCode::places
    uint32_t inlined = kNoIndex;    // index into FunctionCode::inlined; kNoIndex = the function itself
    bool operator==(const SourcePlace&) const = default;
};

enum class ChecksumKind : uint8_t { None, Md5, Sha1, Sha256 };

struct SourceFile
{
    std::string path;               // as the compiler wrote it. Untrusted: do not open it directly
    ChecksumKind kind = ChecksumKind::None;
    std::vector<uint8_t> checksum;  // of the contents at the time it was compiled
};

struct FunctionCode
{
    Frame start = 0;
    std::string name;                       // "module!function"
    std::string moduleDescription;          // from the version resource of the file; may be empty
    bool named = false;                     // false: the name was made up from the address
    bool truncated = false;                 // the function is too large and its end is missing
    std::vector<Instruction> instructions;  // by address; there may be gaps between the parts of a function
    std::vector<SourcePlace> places;
    std::vector<SourceFile> files;
    std::vector<std::string> inlined;       // "module!function"

    // The instruction that contains the address; kNoIndex if none does.
    uint32_t indexOf(uint32_t rva) const
    {
        auto next = std::ranges::upper_bound(instructions, rva, {}, &Instruction::rva);
        if (next == instructions.begin()) return kNoIndex;
        const Instruction& found = *std::prev(next);
        return rva - found.rva < found.length ? (uint32_t)(next - instructions.begin() - 1) : kNoIndex;
    }
    // The innermost place of the instruction in that file; kNoIndex if it has none there.
    uint32_t placeIn(uint32_t instruction, uint32_t file) const
    {
        // A caller is always stored before what was inlined into it, so this ends.
        for (uint32_t place = instructions[instruction].place; place < places.size();)
        {
            if (places[place].file == file) return place;
            const uint32_t caller = places[place].caller;
            if (caller >= place) break;
            place = caller;
        }
        return kNoIndex;
    }
};

struct SourceText
{
    enum class Match : uint8_t { Unknown, Same, Different };    // compared with the file that was compiled
    std::wstring path;                      // where it was found
    std::vector<std::string> lines;         // UTF-8, without tabs
    Match match = Match::Unknown;
};

// Gives the code of functions. The analysis depends on this interface and not on `symbols`, which implements it.
class CodeProvider
{
public:
    virtual ~CodeProvider() = default;
    // Start of the function that contains the address, or the address itself if unknown.
    virtual Frame functionStart(Frame inside) = 0;
    // A function by its full name, for functions that the trace does not mention.
    virtual std::optional<Frame> findFunction(std::string_view name) = 0;
    // nullptr if it cannot be read, with the reason in error, or if a stop was requested.
    virtual std::shared_ptr<const FunctionCode> code(Frame inside, std::string& error, std::stop_token stop) = 0;
};
}

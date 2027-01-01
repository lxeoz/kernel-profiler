#pragma once
#include "model/code.h"

#include <cstddef>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace kprof
{
enum class CodeWidth : uint8_t { Bits32, Bits64 };

// Gives the text to write instead of an address (an RVA). If it is empty, the number is written.
using AddressNamer = std::function<std::string(uint32_t address)>;

// Decodes instructions one after another. Bytes that are not an instruction, such as data that the
// compiler left among the code, appear as "db 0x..". It never reads outside `code`.
std::vector<Instruction> disassemble(std::span<const std::byte> code, uint32_t rva, CodeWidth width, const AddressNamer& namer, std::stop_token stop = {});

struct CodeExtent
{
    uint32_t begin = 0, end = 0;
    bool contains(uint32_t rva) const { return rva >= begin && rva < end; }
};
// Splits code that has no function table: a function starts after padding and ends where execution cannot
// go on. This works for the small functions that need no entry in .pdata.
std::vector<CodeExtent> findFunctions(std::span<const std::byte> code, uint32_t rva, CodeWidth width);
}

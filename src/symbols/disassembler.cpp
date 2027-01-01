#include "symbols/disassembler.h"

#include <Zydis.h>
#include <algorithm>
#include <cstdio>
#include <string_view>
#include <utility>

namespace kprof
{
namespace
{
constexpr std::byte kPadding{ 0xCC };       // int3: the compiler fills the gaps between functions with it

// The RVA that an operand refers to, if it is relative to the instruction; kNoIndex for others, such as
// the fixed offset of gs:[0x188].
uint32_t addressOf(const ZydisDecodedInstruction& instruction, const ZydisDecodedOperand& operand, uint64_t rva)
{
    const bool relative = operand.type == ZYDIS_OPERAND_TYPE_MEMORY ? operand.mem.base == ZYDIS_REGISTER_RIP && operand.mem.index == ZYDIS_REGISTER_NONE
        : operand.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && operand.imm.is_relative;
    ZyanU64 address = 0;
    if (!relative || !ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instruction, &operand, rva, &address)) || address >= kNoIndex) return kNoIndex;
    return (uint32_t)address;
}

// Zydis writes "jnbe" where compilers and debuggers write "ja".
void useCommonName(std::string& text)
{
    static constexpr std::pair<std::string_view, std::string_view> kSuffixes[] = { { "nbe", "a" }, { "nb", "ae" }, { "nle", "g" }, { "nl", "ge" }, { "nz", "ne" }, { "z", "e" } };
    for (std::string_view family : { "j", "cmov", "set" })
    {
        if (!text.starts_with(family)) continue;
        const std::string_view suffix = std::string_view(text).substr(family.size(), text.find(' ') - family.size());
        for (const auto& [from, to] : kSuffixes)
            if (suffix == from) { text.replace(family.size(), from.size(), to); return; }
    }
}

class Decoder
{
public:
    explicit Decoder(CodeWidth width)
    {
        const bool wide = width == CodeWidth::Bits64;
        ZydisDecoderInit(&decoder_, wide ? ZYDIS_MACHINE_MODE_LONG_64 : ZYDIS_MACHINE_MODE_LEGACY_32, wide ? ZYDIS_STACK_WIDTH_64 : ZYDIS_STACK_WIDTH_32);
    }

    bool next(std::span<const std::byte> code)
    {
        return ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder_, code.data(), code.size(), &instruction, operands));
    }

    Flow flow() const
    {
        switch (instruction.meta.category)
        {
        case ZYDIS_CATEGORY_COND_BR: return Flow::Branch;
        case ZYDIS_CATEGORY_UNCOND_BR: return Flow::Jump;
        case ZYDIS_CATEGORY_CALL: return Flow::Call;
        case ZYDIS_CATEGORY_RET: return Flow::Stop;
        default: break;
        }
        switch (instruction.mnemonic)
        {
        case ZYDIS_MNEMONIC_INT3: case ZYDIS_MNEMONIC_UD0: case ZYDIS_MNEMONIC_UD1: case ZYDIS_MNEMONIC_UD2: return Flow::Stop;
        case ZYDIS_MNEMONIC_INT:                // __fastfail does not return
            return operands[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && operands[0].imm.value.u == kFastFail ? Flow::Stop : Flow::Next;
        default: return Flow::Next;
        }
    }

    uint32_t addressIn(ZydisOperandType type, uint32_t rva) const
    {
        for (uint8_t i = 0; i < instruction.operand_count_visible; ++i)
            if (operands[i].type == type)
                if (const uint32_t address = addressOf(instruction, operands[i], rva); address != kNoIndex) return address;
        return kNoIndex;
    }

    ZydisDecodedInstruction instruction{};
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT]{};

private:
    static constexpr uint64_t kFastFail = 0x29;     // number of the interrupt of __fastfail

    ZydisDecoder decoder_{};
};

// Writes instructions, with names instead of addresses.
class Writer
{
public:
    explicit Writer(const AddressNamer& namer) : namer_(namer)
    {
        ZydisFormatterInit(&formatter_, ZYDIS_FORMATTER_STYLE_INTEL);
        ZydisFormatterSetProperty(&formatter_, ZYDIS_FORMATTER_PROP_ADDR_PADDING_ABSOLUTE, ZYDIS_PADDING_DISABLED);
        ZydisFormatterSetProperty(&formatter_, ZYDIS_FORMATTER_PROP_DISP_PADDING, ZYDIS_PADDING_DISABLED);
        ZydisFormatterSetProperty(&formatter_, ZYDIS_FORMATTER_PROP_IMM_PADDING, ZYDIS_PADDING_DISABLED);
        const void* hook = reinterpret_cast<const void*>(&printAddress);
        ZydisFormatterSetHook(&formatter_, ZYDIS_FORMATTER_FUNC_PRINT_ADDRESS_ABS, &hook);
        original_ = reinterpret_cast<ZydisFormatterFunc>(const_cast<void*>(hook));
    }

    std::string write(const Decoder& decoder, uint32_t rva)
    {
        char text[256];
        name_.clear();
        if (!ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&formatter_, &decoder.instruction, decoder.operands, decoder.instruction.operand_count_visible,
                text, sizeof(text), rva, this))) return ZydisMnemonicGetString(decoder.instruction.mnemonic);
        std::string out = text;
        useCommonName(out);
        if (size_t at = out.find(kMark); at != std::string::npos) out.replace(at, 1, name_);
        return out;
    }

private:
    // Zydis writes to a small buffer where a C++ name may not fit: this marks where to put it later.
    static constexpr char kMark = '\x01';

    static ZyanStatus printAddress(const ZydisFormatter* formatter, ZydisFormatterBuffer* buffer, ZydisFormatterContext* context)
    {
        auto& self = *static_cast<Writer*>(context->user_data);
        const uint32_t address = addressOf(*context->instruction, *context->operand, context->runtime_address);
        if (!self.namer_ || !self.name_.empty() || address == kNoIndex) return self.original_(formatter, buffer, context);
        self.name_ = self.namer_(address);
        if (self.name_.empty()) return self.original_(formatter, buffer, context);

        ZyanString* text = nullptr;
        if (ZyanStatus failed = ZydisFormatterBufferAppend(buffer, ZYDIS_TOKEN_SYMBOL); !ZYAN_SUCCESS(failed)) return failed;
        if (ZyanStatus failed = ZydisFormatterBufferGetString(buffer, &text); !ZYAN_SUCCESS(failed)) return failed;
        // The size includes the final zero.
        ZyanVector& chars = text->vector;
        if (!chars.size || chars.size >= chars.capacity) return ZYAN_STATUS_INSUFFICIENT_BUFFER_SIZE;
        auto* data = static_cast<char*>(chars.data);
        data[chars.size - 1] = kMark;
        data[chars.size++] = 0;
        return ZYAN_STATUS_SUCCESS;
    }

    const AddressNamer& namer_;
    ZydisFormatter formatter_{};
    ZydisFormatterFunc original_ = nullptr;
    std::string name_;
};
}

std::vector<Instruction> disassemble(std::span<const std::byte> code, uint32_t rva, CodeWidth width, const AddressNamer& namer, std::stop_token stop)
{
    constexpr size_t kStopCheckEvery = 256;
    Decoder decoder(width);
    Writer writer(namer);
    std::vector<Instruction> out;
    code = code.first(std::min<size_t>(code.size(), kNoIndex - rva));
    for (size_t at = 0; at < code.size(); at += out.back().length)
    {
        if (out.size() % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        Instruction& next = out.emplace_back(Instruction{ .rva = rva + (uint32_t)at });
        if (!decoder.next(code.subspan(at)))
        {
            char text[16];
            snprintf(text, sizeof(text), "db 0x%02X", (unsigned)code[at]);
            next.text = text;
            continue;
        }
        next.length = decoder.instruction.length;
        next.flow = decoder.flow();
        next.target = decoder.addressIn(ZYDIS_OPERAND_TYPE_IMMEDIATE, next.rva);
        next.data = decoder.addressIn(ZYDIS_OPERAND_TYPE_MEMORY, next.rva);
        next.text = writer.write(decoder, next.rva);
    }
    return out;
}

std::vector<CodeExtent> findFunctions(std::span<const std::byte> code, uint32_t rva, CodeWidth width)
{
    constexpr uint32_t kAlignment = 16;     // where the compiler starts functions
    // Limits the instructions to decode: in a tampered file, the same data could be read again from every possible start for minutes.
    size_t budget = code.size() * 4;
    Decoder decoder(width);
    std::vector<CodeExtent> out;
    code = code.first(std::min<size_t>(code.size(), kNoIndex - rva));
    auto aligned = [&](size_t at) { return (rva + at) % kAlignment == 0; };

    for (size_t at = 0; at < code.size() && budget;)
    {
        if (code[at] == kPadding) { ++at; continue; }
        const size_t begin = at;
        size_t farthest = at;               // the function reaches at least here, because it has a jump to this address
        bool nops = true, valid = true;
        for (bool open = true; open && at < code.size();)
        {
            if (!budget || !decoder.next(code.subspan(at))) { valid = false; break; }
            --budget;
            const size_t next = at + decoder.instruction.length;
            nops = nops && decoder.instruction.mnemonic == ZYDIS_MNEMONIC_NOP;
            const Flow flow = decoder.flow();
            if (flow == Flow::Branch)
            {
                const uint32_t target = decoder.addressIn(ZYDIS_OPERAND_TYPE_IMMEDIATE, rva + (uint32_t)at);
                if (target != kNoIndex && target > rva + at && target - rva < code.size()) farthest = std::max<size_t>(farthest, target - rva);
            }
            at = next;
            if (nops && aligned(at)) break;     // it was only padding
            if ((flow == Flow::Stop || flow == Flow::Jump) && at > farthest)
                open = at < code.size() && code[at] != kPadding && !aligned(at);
        }
        if (!valid)
        {
            // Data, or not the start of an instruction: try again at the next place where a function could start.
            at = begin + 1;
            while (at < code.size() && !aligned(at)) ++at;
            continue;
        }
        if (!nops) out.push_back({ rva + (uint32_t)begin, rva + (uint32_t)at });
    }
    return out;
}
}

#include "symbols/module_symbols.h"
#include "symbols/file_version.h"
#include "symbols/pe_reader.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>

namespace kprof
{
namespace
{
constexpr uint32_t kMaxCode = 1 << 20;      // bytes of a function; larger ones are cut
constexpr uint32_t kMaxGap = 1 << 20;       // bytes without functions that are worth reading
constexpr uint32_t kMaxLoose = 1 << 16;     // bytes to read when only the start is known
constexpr uint32_t kMaxOffset = 0x1000;     // a symbol farther than this from an address is not related to it

std::string hex(const char* prefix, uint32_t value)
{
    char text[24];
    snprintf(text, sizeof(text), "%s%X", prefix, value);
    return text;
}
}

void ModuleSymbols::loadPdb(DbgHelpSession& session, const std::wstring& folders)
{
    const auto loaded = session.load(index_, file_, image_.sizeOfImage, folders);
    session_ = loaded.pdb ? &session : nullptr;
    lines_ = loaded.lines;
}

CodeWidth ModuleSymbols::width() const
{
    return image_.machine == IMAGE_FILE_MACHINE_I386 ? CodeWidth::Bits32 : CodeWidth::Bits64;
}

std::vector<std::byte> ModuleSymbols::read(uint32_t rva, uint32_t size) const
{
    std::vector<std::byte> out;
    (void)withMappedFile(file_, [&](std::span<const std::byte> bytes) {
        PeReader file(bytes);
        PeHeaders headers;
        // An update may have replaced it since it was opened.
        if (!file.readHeaders(headers) || headers.timeDateStamp != image_.timeDateStamp || headers.sizeOfImage != image_.sizeOfImage) return;
        if (!file.isCode(rva)) return;
        const auto rest = file.restOfSection(rva);
        out.assign(rest.begin(), rest.begin() + std::min<size_t>(rest.size(), size));
    });
    return out;
}

const PeLinks& ModuleSymbols::links() const
{
    if (!links_) links_ = PeLinks::read(file_).value_or(PeLinks());
    return *links_;
}

std::optional<CodeExtent> ModuleSymbols::leafAt(uint32_t rva) const
{
    auto section = std::ranges::find_if(image_.codeSections, [&](const CodeSection& s) { return rva >= s.begin && rva < s.end; });
    if (image_.functions.empty() || section == image_.codeSections.end()) return {};
    const uint32_t gap = std::max(image_.gapStart(rva), section->begin);
    auto [known, added] = leaves_.try_emplace(gap);
    if (added)
    {
        auto next = std::ranges::upper_bound(image_.functions, rva, {}, &FunctionRange::begin);
        const uint32_t end = next == image_.functions.end() ? section->end : std::min(next->begin, section->end);
        known->second = findFunctions(read(gap, std::min(end - gap, kMaxGap)), gap, width());
    }
    auto found = std::ranges::find_if(known->second, [&](const CodeExtent& extent) { return extent.contains(rva); });
    return found == known->second.end() ? std::nullopt : std::optional(*found);
}

bool ModuleSymbols::holds(uint32_t symbol, uint32_t rva) const
{
    if (image_.functions.empty()) return true;      // there is nothing to check it with
    const FunctionRange *a = image_.rangeAt(symbol), *b = image_.rangeAt(rva);
    if (a && b) return a->function == b->function;
    return !a && !b && symbol >= image_.gapStart(rva);
}

ModuleSymbols::Function ModuleSymbols::functionAt(uint32_t rva) const
{
    // A public PDB lacks some functions: the closest name before the address can be that of another one.
    if (session_)
        if (auto symbol = session_->symbolAt(index_, rva); symbol && holds(symbol->start, rva)) return { symbol->start, std::move(symbol->name), true };
    // Names made up from the address are skipped, because the code below gives the same ones.
    if (packed_)
        if (const PackedNames::Function* f = packed_->functionAt(rva); f && f->known) return { f->start, packed_->nameOf(*f), true };
    if (image_.functions.empty()) return { rva, {}, false };

    const FunctionRange* range = image_.rangeAt(rva);
    const auto leaf = range ? std::nullopt : leafAt(rva);
    if (!range && !leaf) return { image_.gapStart(rva), hex("leaf_", image_.gapStart(rva)), false };
    const uint32_t start = range ? range->function : leaf->begin;
    if (const ExportedFunction* e = links().exportAtOrBefore(rva); e && e->rva >= start && holds(e->rva, rva))
        return { e->rva, DbgHelpSession::undecorated(e->name), true };
    return { start, hex("sub_", start), false };
}

std::optional<uint32_t> ModuleSymbols::find(const std::string& function) const
{
    for (const char* prefix : { "sub_", "leaf_" })
        if (function.starts_with(prefix))
        {
            char* end = nullptr;
            const unsigned long rva = strtoul(function.c_str() + strlen(prefix), &end, 16);
            if (!*end && rva && rva < image_.sizeOfImage && functionAt(rva).name == function) return (uint32_t)rva;
        }
    if (session_)
        if (auto rva = session_->addressOf(index_, function)) return rva;
    if (packed_)
        if (auto rva = packed_->startOf(function)) return rva;
    if (const ExportedFunction* e = links().exportNamed(function)) return e->rva;
    return {};
}

std::vector<std::string> ModuleSymbols::inlinedAt(uint32_t rva, bool returnAddress) const
{
    if (!session_ || !lines_ || (returnAddress && !rva)) return {};
    return session_->inlinedAt(index_, returnAddress ? rva - 1 : rva);
}

std::vector<CodeExtent> ModuleSymbols::partsOf(uint32_t rva, uint32_t start) const
{
    if (const FunctionRange* range = image_.rangeAt(rva))
    {
        std::vector<CodeExtent> parts;
        for (const FunctionRange& r : image_.functions)
            if (r.function == range->function)
            {
                // In a tampered file, the ranges may overlap.
                const uint32_t begin = parts.empty() ? r.begin : std::max(r.begin, parts.back().end);
                if (begin < r.end) parts.push_back({ begin, r.end });
            }
        return parts;
    }
    if (auto leaf = leafAt(rva)) return { { std::min(start, leaf->begin), leaf->end } };
    // Only the start is known: code() stops where another function begins.
    if (!session_) return {};
    uint32_t end = start + std::min(kMaxLoose, UINT32_MAX - start);
    if (auto next = std::ranges::upper_bound(image_.functions, start, {}, &FunctionRange::begin); next != image_.functions.end()) end = std::min(end, next->begin);
    return { { start, end } };
}

std::string ModuleSymbols::nameOf(uint32_t address, uint32_t ownStart) const
{
    if (!address) return "__ImageBase";     // offsets in jump tables count from here
    if (const ImportedFunction* import = links().importAt(address)) return import->name;
    std::string name;
    uint32_t start = address;
    if (image_.rangeAt(address) || (!session_ && leafAt(address)))
    {
        Function function = functionAt(address);
        if (function.start == ownStart) return {};      // a jump inside the function: the address says more
        name = std::move(function.name);
        start = function.start;
    }
    else if (auto symbol = session_ ? session_->symbolAt(index_, address) : std::nullopt)
    {
        if (symbol->start == ownStart || address - symbol->start >= kMaxOffset) return {};
        name = std::move(symbol->name);
        start = symbol->start;
    }
    if (name.empty() || start == address) return name;
    return name + hex("+0x", address - start);
}

std::shared_ptr<const FunctionCode> ModuleSymbols::code(uint32_t rva, const std::function<std::string(const std::string&)>& properModule, std::string& error, std::stop_token stop) const
{
    if (image_.machine != IMAGE_FILE_MACHINE_AMD64 && image_.machine != IMAGE_FILE_MACHINE_I386)
    {
        error = "This module is for another kind of processor.";
        return nullptr;
    }
    const Function function = functionAt(rva);
    auto out = std::make_shared<FunctionCode>();
    out->start = (Frame)index_ << 32 | function.start;
    out->name = name_ + "!" + function.name;
    out->named = function.known;
    out->moduleDescription = fileDescription(file_);

    // The same functions and variables appear many times.
    std::unordered_map<uint32_t, std::string> names;
    const AddressNamer namer = [&](uint32_t address) {
        auto [it, added] = names.try_emplace(address);
        if (added) it->second = nameOf(address, function.start);
        return it->second;
    };
    uint32_t total = 0;
    for (const CodeExtent& part : partsOf(rva, function.start))
    {
        if (total >= kMaxCode) { out->truncated = true; break; }
        const uint32_t size = std::min(part.end - part.begin, kMaxCode - total);
        out->truncated |= size < part.end - part.begin;
        total += size;
        std::vector<Instruction> read = disassemble(this->read(part.begin, size), part.begin, width(), namer, stop);
        // Assembly code can have several named entry points in a single range, and if only the start
        // was known, the next function comes after this one: leave those out.
        if (session_)
            std::erase_if(read, [&](const Instruction& i) { return stop.stop_requested() || functionAt(i.rva).start != function.start; });
        out->instructions.append_range(std::move(read));
    }
    if (stop.stop_requested()) return nullptr;
    if (out->instructions.empty())
    {
        error = "The code of this function could not be found in the file.";
        return nullptr;
    }

    for (Instruction& i : out->instructions)
    {
        if (i.flow != Flow::Call && i.flow != Flow::Jump) continue;
        if (i.data != kNoIndex)
        {
            if (const ImportedFunction* import = links().importAt(i.data)) i.calls = properModule(import->module) + "!" + import->name;
        }
        else if (i.target != kNoIndex && out->indexOf(i.target) == kNoIndex)
        {
            const Function target = functionAt(i.target);
            if (!target.name.empty()) i.calls = name_ + "!" + target.name;
        }
    }
    if (session_ && lines_) addPlaces(*out, stop);
    return stop.stop_requested() ? nullptr : out;
}

void ModuleSymbols::addPlaces(FunctionCode& code, std::stop_token stop) const
{
    std::map<std::string, uint32_t> files, functions;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>, uint32_t> places;
    auto intern = [](std::map<std::string, uint32_t>& known, const std::string& text, auto add) {
        auto [it, added] = known.try_emplace(text, (uint32_t)known.size());
        if (added) add();
        return it->second;
    };
    for (Instruction& instruction : code.instructions)
    {
        if (stop.stop_requested()) return;
        std::vector<PdbPlace> chain = session_->placesAt(index_, instruction.rva);
        for (auto place = chain.rbegin(); place != chain.rend(); ++place)
        {
            SourcePlace next{ .line = place->line, .caller = instruction.place };
            if (!place->file.empty()) next.file = intern(files, place->file, [&] { code.files.push_back({ place->file }); });
            if (!place->function.empty()) next.inlined = intern(functions, place->function, [&] { code.inlined.push_back(name_ + "!" + place->function); });
            if (next.file == kNoIndex && next.inlined == kNoIndex) continue;
            auto [it, added] = places.try_emplace({ next.file, next.line, next.caller, next.inlined }, (uint32_t)code.places.size());
            if (added) code.places.push_back(next);
            instruction.place = it->second;
        }
    }
    for (SourceFile& file : code.files) session_->readChecksum(index_, file);
}
}

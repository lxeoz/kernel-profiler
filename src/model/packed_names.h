#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kprof
{
// Function names of a module, saved inside the capture for a PC that does not have the file. They cover only the addresses that
// the capture mentions. All addresses are RVAs.
struct PackedNames
{
    struct Function
    {
        uint32_t start = 0;
        uint32_t text = 0;          // index into texts, without the module. An empty text means no name
        bool known = false;         // false: the name was made up from the address
    };
    // Consecutive addresses of the capture that are in the same function. Nothing is known of what is between two runs.
    struct Run { uint32_t first = 0, last = 0, function = 0; };
    // An address with inlined functions, and their index in lists.
    struct Place { uint32_t rva = 0, list = 0; };

    std::string description;                        // from the version resource of the file; may be empty
    std::vector<std::string> texts;
    std::vector<Function> functions;
    std::vector<Run> runs;                          // by address and without overlaps
    std::vector<std::vector<uint32_t>> lists;       // indices into texts, innermost first
    std::vector<Place> inlined[2];                  // by address. [0] for samples, [1] for return addresses

    const Function* functionAt(uint32_t rva) const
    {
        const auto next = std::ranges::upper_bound(runs, rva, {}, &Run::first);
        if (next == runs.begin() || rva > std::prev(next)->last) return nullptr;
        return &functions[std::prev(next)->function];
    }
    const std::string& nameOf(const Function& function) const { return texts[function.text]; }
    std::optional<uint32_t> startOf(std::string_view name) const
    {
        for (const Function& function : functions)
            if (!name.empty() && nameOf(function) == name) return function.start;
        return {};
    }
    // Index into lists.
    std::optional<uint32_t> inlinedAt(uint32_t rva, bool returnAddress) const
    {
        const std::vector<Place>& places = inlined[returnAddress];
        const auto found = std::ranges::lower_bound(places, rva, {}, &Place::rva);
        return found != places.end() && found->rva == rva ? std::optional(found->list) : std::nullopt;
    }
    // Whether the names come from symbols. If the PC that saved them had none, only exported functions have a real name.
    // With symbols almost all do.
    bool fromSymbols() const
    {
        const size_t known = (size_t)std::ranges::count_if(functions, &Function::known);
        return known && known * 10 >= functions.size() * 9;
    }
    bool hasInlined() const { return !inlined[0].empty() || !inlined[1].empty(); }
};
}

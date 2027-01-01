#include "symbols/name_pack.h"

#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kprof
{
namespace
{
// Keeps each text once and gives its position.
class Texts
{
public:
    explicit Texts(std::vector<std::string>& texts) : texts_(texts) {}
    uint32_t operator()(std::string text)
    {
        const auto [known, added] = index_.try_emplace(std::move(text), (uint32_t)texts_.size());
        if (added) texts_.push_back(known->first);
        return known->second;
    }

private:
    std::vector<std::string>& texts_;
    std::unordered_map<std::string, uint32_t> index_;
};
}

PackedNames packNames(const ModuleSymbols& symbols, const AddressesToName& addresses, std::stop_token stop)
{
    PackedNames out;
    Texts textOf(out.texts);
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> functions;        // by start and name
    for (uint32_t rva : addresses.all)
    {
        if (stop.stop_requested()) return out;
        ModuleSymbols::Function function = symbols.functionAt(rva);
        const uint32_t text = textOf(std::move(function.name));
        const auto [known, added] = functions.try_emplace({ function.start, text }, (uint32_t)out.functions.size());
        if (added) out.functions.push_back({ function.start, text, function.known });
        if (!out.runs.empty() && out.runs.back().function == known->second) out.runs.back().last = rva;
        else out.runs.push_back({ rva, rva, known->second });
    }

    std::map<std::vector<uint32_t>, uint32_t> lists;
    for (bool returnAddress : { false, true })
        for (uint32_t rva : returnAddress ? addresses.returns : addresses.samples)
        {
            if (stop.stop_requested()) return out;
            std::vector<uint32_t> list;
            for (std::string& name : symbols.inlinedAt(rva, returnAddress)) list.push_back(textOf(std::move(name)));
            if (list.empty()) continue;
            const auto [known, added] = lists.try_emplace(std::move(list), (uint32_t)out.lists.size());
            if (added) out.lists.push_back(known->first);
            out.inlined[returnAddress].push_back({ rva, known->second });
        }
    return out;
}
}

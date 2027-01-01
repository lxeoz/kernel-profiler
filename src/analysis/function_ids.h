#pragma once
#include "model/frame_namer.h"
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Internal to analysis.
namespace kprof
{
// Numbers functions: two addresses with the same name share an identifier. The name of each address is requested
// only once.
class FunctionIds
{
public:
    explicit FunctionIds(FrameNamer& namer) : namer_(namer) {}

    // The functions at that address: the ones inlined there, innermost first, and then the one that contains them.
    // See FrameNamer::inlined. Valid until the next call.
    std::span<const uint32_t> operator()(Frame frame, bool returnAddress)
    {
        auto [known, added] = byFrame_[returnAddress].try_emplace(frame);
        if (added)
        {
            const size_t begin = lists_.size();
            for (const std::string& name : namer_.inlined(frame, returnAddress)) lists_.push_back(idOf(name));
            lists_.push_back(idOf(namer_.name(frame)));
            holds_[lists_.back()] = true;
            known->second = { begin, lists_.size() - begin };
        }
        return std::span(lists_).subspan(known->second.begin, known->second.count);
    }

    std::string_view name(uint32_t id) const { return names_[id]; }
    // Whether it has only been seen inlined into other functions.
    bool alwaysInlined(uint32_t id) const { return !holds_[id]; }

private:
    struct List { size_t begin = 0, count = 0; };

    uint32_t idOf(std::string_view name)
    {
        auto [it, added] = byName_.try_emplace(name, (uint32_t)names_.size());
        if (added)
        {
            names_.push_back(name);
            holds_.push_back(false);
        }
        return it->second;
    }

    FrameNamer& namer_;
    std::unordered_map<Frame, List> byFrame_[2];    // by returnAddress
    std::vector<uint32_t> lists_;
    std::vector<bool> holds_;       // by function: seen as the one that contains the address
    // The views point to the strings of the FrameNamer, which live as long as it does.
    std::unordered_map<std::string_view, uint32_t> byName_;
    std::vector<std::string_view> names_;
};
}

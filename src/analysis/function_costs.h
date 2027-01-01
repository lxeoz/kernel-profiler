#pragma once
#include "model/frame_namer.h"

#include <span>
#include <stop_token>
#include <unordered_set>

namespace kprof
{
struct FunctionCost
{
    std::string name;
    uint32_t self = 0;                      // samples in the function itself
    uint32_t total = 0;                     // samples with the function on the stack (once per sample)
    bool inlined = false;                   // it only appears inlined into other functions
};

// If a stop is requested it returns early with an empty result.
std::vector<FunctionCost> functionCosts(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, std::stop_token stop = {});
std::vector<FunctionCost> topBySelf(std::vector<FunctionCost> costs, size_t count);
std::vector<FunctionCost> topByTotal(std::vector<FunctionCost> costs, size_t count);

// Modules on the stack of at least minRatio of the samples: the only ones worth symbolizing.
std::unordered_set<uint32_t> relevantModules(const Trace& trace, std::span<const uint32_t> samples, double minRatio);
}

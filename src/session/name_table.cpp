#include "session/name_table.h"
#include "base/text.h"

#include <algorithm>
#include <map>
#include <string_view>
#include <unordered_set>

namespace kprof
{
namespace
{
const std::string kKernelCode = "?!kernel, no module";
const std::string kDynamicCode = "?!dynamic code (JIT)";
const std::string kUnknownModule = "?!unknown module";
}

ModuleNames::ModuleNames(std::vector<uint32_t> rvas, const std::function<const std::string&(uint32_t)>& nameOf, NameSource source)
    : source_(source), rvas_(std::move(rvas))
{
    std::unordered_map<std::string_view, uint32_t> known;
    text_.reserve(rvas_.size());
    for (uint32_t rva : rvas_)
    {
        const std::string& name = nameOf(rva);
        auto [it, added] = known.try_emplace(name, (uint32_t)texts_.size());
        if (added) texts_.push_back(name);
        text_.push_back(it->second);
    }
    texts_.shrink_to_fit();
}

const std::string* ModuleNames::find(uint32_t rva) const
{
    auto it = std::ranges::lower_bound(rvas_, rva);
    return it != rvas_.end() && *it == rva ? &texts_[text_[it - rvas_.begin()]] : nullptr;
}

std::shared_ptr<const ModuleNames> ModuleNames::withInlined(const ModuleNames& names, const ModuleAddresses& addresses, const InlinedAt& inlinedAt, std::stop_token stop)
{
    auto out = std::make_shared<ModuleNames>(names);
    std::map<std::vector<std::string>, uint32_t> known;
    for (bool returnAddress : { false, true })
        for (uint32_t rva : returnAddress ? addresses.returns : addresses.samples)
        {
            if (stop.stop_requested()) return out;
            const auto functions = inlinedAt(rva, returnAddress);
            if (functions.empty()) continue;
            auto [it, added] = known.try_emplace({ functions.begin(), functions.end() }, (uint32_t)out->lists_.size());
            if (added) out->lists_.push_back(it->first);
            out->inlinedAt_[returnAddress].emplace(rva, it->second);
        }
    return out;
}

std::span<const std::string> ModuleNames::inlined(uint32_t rva, bool returnAddress) const
{
    auto found = inlinedAt_[returnAddress].find(rva);
    return found == inlinedAt_[returnAddress].end() ? std::span<const std::string>{} : lists_[found->second];
}

ModuleAddresses addressesIn(const Trace& trace, uint32_t module, std::stop_token stop)
{
    std::unordered_set<uint32_t> samples, returns;
    for (const auto& stack : trace.stacks)
    {
        if (stop.stop_requested()) return {};
        for (size_t i = 0; i < stack.size(); ++i)
            if (frameModule(stack[i]) == module) (i ? returns : samples).insert(frameRva(stack[i]));
    }
    for (const Sample& sample : trace.samples)
        if (frameModule(sample.ip) == module) samples.insert(frameRva(sample.ip));
    return { { samples.begin(), samples.end() }, { returns.begin(), returns.end() } };
}

NameTable::NameTable(const Trace& trace) : modules_(trace.modules.size())
{
    std::vector<std::string> texts;
    texts.reserve(trace.modules.size());
    for (const Module& module : trace.modules) texts.push_back(narrow(fileNameOf(module.path)) + "!(symbols not loaded)");
    provisional_ = std::make_shared<const std::vector<std::string>>(std::move(texts));
    managed_ = std::make_shared<const std::vector<std::string>>(trace.managedFunctions);
}

std::shared_ptr<const NameTable> NameTable::with(uint32_t module, std::shared_ptr<const ModuleNames> names) const
{
    auto next = std::make_shared<NameTable>(*this);
    if (module < next->modules_.size()) next->modules_[module] = std::move(names);
    return next;
}

const std::string& NameTable::find(Frame frame) const
{
    uint32_t module = frameModule(frame), rva = frameRva(frame);
    if (isManaged(frame) && rva - kFirstManaged < managed_->size()) return (*managed_)[rva - kFirstManaged];
    if (module == kNoModule) return rva == 1 ? kKernelCode : kDynamicCode;
    if (module >= modules_.size()) return kUnknownModule;
    if (modules_[module])
        if (const std::string* name = modules_[module]->find(rva)) return *name;
    return (*provisional_)[module];
}

std::span<const std::string> NameTable::inlined(Frame frame, bool returnAddress) const
{
    const uint32_t module = frameModule(frame);
    return resolved(module) ? modules_[module]->inlined(frameRva(frame), returnAddress) : std::span<const std::string>{};
}

std::vector<Frame> distinctFrames(const Trace& trace, std::stop_token stop)
{
    // Compacted every so often, because the same addresses appear in thousands of stacks.
    constexpr size_t kStep = 1 << 20;
    std::vector<Frame> frames;
    size_t limit = kStep;
    auto compact = [&] {
        std::ranges::sort(frames);
        frames.erase(std::ranges::unique(frames).begin(), frames.end());
        limit = frames.size() + kStep;
    };
    for (const auto& stack : trace.stacks)
    {
        frames.insert(frames.end(), stack.begin(), stack.end());
        if (frames.size() < limit) continue;
        if (stop.stop_requested()) return {};
        compact();
    }
    for (const Sample& sample : trace.samples) frames.push_back(sample.ip);
    for (const CounterSample& sample : trace.counters.samples) frames.push_back(sample.ip);
    compact();
    for (const Interrupt& interrupt : trace.interrupts) frames.push_back(interrupt.routine);
    compact();
    return stop.stop_requested() ? std::vector<Frame>{} : std::move(frames);
}
}

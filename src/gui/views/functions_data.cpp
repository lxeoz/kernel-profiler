#include "gui/views/functions_data.h"
#include "base/text.h"

#include <algorithm>

namespace kprof::gui
{
std::vector<ModuleCost> moduleCosts(const Trace& trace, std::span<const uint32_t> samples, const CodeKinds& kinds, std::stop_token stop)
{
    constexpr size_t kStopCheckEvery = 4096;
    std::vector<ModuleCost> costs(1);           // the first one is for code outside any module
    std::vector<uint32_t> idOf(trace.modules.size());
    std::unordered_map<std::string, uint32_t> byName;
    for (size_t i = 0; i < trace.modules.size(); ++i)
    {
        std::string name = narrow(fileNameOf(trace.modules[i].path));
        const auto [found, isNew] = byName.try_emplace(std::move(name), (uint32_t)costs.size());
        idOf[i] = found->second;
        if (isNew) costs.push_back({ .name = found->first, .kind = kinds.of(found->first + "!x") });
    }
    const auto managed = (uint32_t)costs.size();
    costs.push_back({ .name = kManagedModule, .kind = kinds.of(std::string(kManagedModule) + "!x") });
    auto moduleOf = [&](Frame frame) { const uint32_t module = frameModule(frame); return module < idOf.size() ? idOf[module] : isManaged(frame) ? managed : 0; };

    // Many samples share a stack, so the modules of each stack are found only once.
    std::vector<std::vector<uint32_t>> ofStack(trace.stacks.size());
    std::vector<size_t> lastSample(costs.size(), SIZE_MAX);
    for (size_t n = 0; n < samples.size(); ++n)
    {
        if (n % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        const Sample& sample = trace.samples[samples[n]];
        auto visit = [&](uint32_t id) { if (std::exchange(lastSample[id], n) != n) ++costs[id].total; };
        ++costs[moduleOf(sample.ip)].self;
        visit(moduleOf(sample.ip));
        for (const int32_t stack : { sample.kernelStack, sample.userStack })
        {
            if (stack < 0) continue;
            std::vector<uint32_t>& ids = ofStack[(size_t)stack];
            if (ids.empty())
                for (Frame frame : trace.stacks[(size_t)stack])
                    if (const uint32_t id = moduleOf(frame); !std::ranges::contains(ids, id)) ids.push_back(id);
            for (uint32_t id : ids) visit(id);
        }
    }
    std::erase_if(costs, [](const ModuleCost& cost) { return !cost.total; });
    return costs;
}

std::string filterForModule(std::string_view module)
{
    // Functions are named "module!function", or "?!..." when there is no module.
    return (module.empty() ? std::string("?") : std::string(module)) + "!";
}
}

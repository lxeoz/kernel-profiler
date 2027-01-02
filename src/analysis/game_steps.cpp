#include "analysis/game_steps.h"
#include "analysis/formatters.h"

#include <algorithm>
#include <format>
#include <unordered_map>

namespace kprof
{
namespace
{
constexpr std::string_view kNames[] = { "Simulation", "Sending to the graphics card", "Present" }, kInSentence[] = { "simulation", "sending to the graphics card", "Present" };
static_assert(std::size(kNames) == (size_t)GamePart::Count && std::size(kInSentence) == std::size(kNames));

struct Marks { std::array<int64_t, (size_t)GameStep::Count> at{}; };       // 0 = not seen
}

std::string_view partName(GamePart part) { return part < GamePart::Count ? kNames[(size_t)part] : std::string_view(); }

GameSteps::GameSteps(const Trace& trace, uint32_t process)
{
    std::unordered_map<uint64_t, Marks> byId;
    for (const GameMarker& marker : trace.graphics.markers)
    {
        if (marker.process != process || marker.step >= GameStep::Count) continue;
        // The first of each kind: a repeated id means that the game started counting again.
        int64_t& at = byId[marker.id].at[(size_t)marker.step];
        if (!at) at = marker.time;
    }
    std::array<std::vector<int64_t>, (size_t)GamePart::Count> all;
    for (const auto& [id, marks] : byId)
    {
        Parts parts{ .simulated = marks.at[(size_t)GameStep::SimulationStart], .presented = marks.at[(size_t)GameStep::PresentStart] };
        if (!parts.presented) continue;         // there is no way to know which frame it belongs to
        for (size_t part = 0; part < parts.times.size(); ++part)
        {
            const int64_t start = marks.at[2 * part], end = marks.at[2 * part + 1];
            if (!start || end < start) continue;
            parts.times[part] = end - start;
            all[part].push_back(end - start);
        }
        frames_.push_back(parts);
    }
    std::ranges::sort(frames_, {}, &Parts::presented);
    for (size_t part = 0; part < all.size(); ++part)
    {
        if (all[part].empty()) continue;
        const auto middle = all[part].begin() + (ptrdiff_t)(all[part].size() / 2);
        std::ranges::nth_element(all[part], middle);
        usual_[part] = *middle;
    }
}

const GameSteps::Parts* GameSteps::find(const GameFrame& frame) const
{
    // The game marks the start of its Present and then calls the real one, maybe after waiting for a while.
    const auto next = std::ranges::upper_bound(frames_, frame.presentStart, {}, &Parts::presented);
    if (next == frames_.begin()) return nullptr;
    const Parts& parts = *std::prev(next);
    const int64_t present = std::max<int64_t>(parts.times[(size_t)GamePart::Present], 0);
    return frame.presentStart <= parts.presented + present ? &parts : nullptr;
}

PartTimes GameSteps::of(const GameFrame& frame) const
{
    const Parts* parts = find(frame);
    return parts ? parts->times : PartTimes{ -1, -1, -1 };
}

int64_t GameSteps::simulationStart(const GameFrame& frame) const
{
    const Parts* parts = find(frame);
    return parts ? parts->simulated : 0;
}

std::string gamePartsText(const Trace& trace, const SlowFrame& slow)
{
    if (slow.window.frame >= trace.graphics.frames.size()) return {};
    const GameFrame& frame = trace.graphics.frames[slow.window.frame];
    const GameSteps steps(trace, frame.process);
    const PartTimes times = steps.of(frame), usual = steps.usual();
    std::vector<size_t> order;
    for (size_t part = 0; part < times.size(); ++part) if (times[part] >= 0) order.push_back(part);
    if (order.empty()) return {};
    std::ranges::stable_sort(order, std::greater{}, [&](size_t part) { return times[part] - usual[part]; });
    std::string text;
    for (size_t part : order)
        text += std::format("{}{} {} (usually {})", text.empty() ? "" : ", ", kInSentence[part], timeText(trace, times[part]), timeText(trace, usual[part]));
    return "What the game says of this frame: " + text + ".";
}

std::string gamePartsText(const Trace& trace, uint32_t process, std::span<const uint32_t> frames)
{
    constexpr size_t kFewest = 3;
    constexpr double kLonger = 1.25, kLeastMs = 0.5;
    const GameSteps steps(trace, process);
    if (!steps.known()) return {};
    std::array<std::vector<int64_t>, (size_t)GamePart::Count> all;
    for (const uint32_t frame : frames)
    {
        const PartTimes times = steps.of(trace.graphics.frames[frame]);
        for (size_t part = 0; part < times.size(); ++part) if (times[part] >= 0) all[part].push_back(times[part]);
    }
    std::string text;
    for (size_t part = 0; part < all.size(); ++part)
    {
        if (all[part].size() < kFewest || all[part].size() * 2 < frames.size()) continue;
        const int64_t usual = steps.usual()[part];
        const auto middle = all[part].begin() + (ptrdiff_t)((all[part].size() - 1) / 2);
        std::ranges::nth_element(all[part], middle);
        if ((double)*middle < kLonger * (double)usual || trace.ms(*middle - usual) < kLeastMs) continue;
        text += std::format("{}{} {} (usually {})", text.empty() ? "" : ", ", kInSentence[part], timeText(trace, *middle), timeText(trace, usual));
    }
    return text.empty() ? text : "What the game itself says of the typical one of these frames: " + text + ".";
}
}

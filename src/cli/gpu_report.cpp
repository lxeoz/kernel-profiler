#include "cli/gpu_report.h"
#include "analysis/gpu_clock.h"
#include "analysis/pc_use.h"

#include <algorithm>
#include <cstdio>

namespace kprof::cli
{
namespace
{
std::string between(const StepSeries::Extremes& speed)
{
    const std::string least = mhzText(speed.least), most = mhzText(speed.most);
    return least == most ? most : least + " to " + most;
}

// The average over the range, weighted by how long each value lasted.
std::optional<double> averageOf(const StepSeries& series, TickRange range)
{
    double sum = 0, length = 0;
    for (int64_t t = range.t0; t < range.t1;)
    {
        const int64_t next = std::min(series.changeAfter(t), range.t1);
        if (const auto value = series.at(t)) sum += (double)*value * (double)(next - t), length += (double)(next - t);
        t = next;
    }
    return length > 0 ? std::optional(sum / length) : std::nullopt;
}
}

void printGraphicsCards(const Trace& trace, TickRange range)
{
    const std::vector<GpuCard> cards = gpuCards(trace);
    range = { std::max(range.t0, trace.start), std::min(range.t1, trace.end) };
    for (size_t i = 0; i < cards.size(); ++i)
    {
        const GpuCard& card = cards[i];
        const auto core = card.core.within(range.t0, range.t1);
        if (!core) continue;
        printf("  Graphics card%s: %s; it can go up to %s%s.\n", cards.size() > 1 ? (" " + std::to_string(i + 1)).c_str() : "", between(*core).c_str(), mhzText(card.mostCore).c_str(),
            card.usual ? (", and its usual speed while busy is " + mhzText(*card.usual)).c_str() : "");
        if (const GraphicsAdapter* named = cards.size() > 1 ? cardNamed(trace, card.adapter) : nullptr) printf("    It is this one: %s.\n", named->name.c_str());
        const auto memory = card.memory.within(range.t0, range.t1);
        const auto use = averageOf(card.use, range);
        if (memory) printf("    Its memory: %s.\n", between(*memory).c_str());
        if (use) printf("    It was working %.0f%% of the time.\n", *use);
        if (const auto power = card.power.within(range.t0, range.t1))
            printf("    It used from %llu%% to %llu%% of the power it is made for, %.0f%% on average.\n", power->least, power->most, averageOf(card.power, range).value_or(0));
    }
}
}

#include "trace/interrupt_timeline.h"

#include <algorithm>
#include <tuple>
#include <unordered_map>

namespace kprof
{
void computeNesting(std::vector<Interrupt>& interrupts)
{
    // By CPU and start; with the same start, the one that contains the other goes first. Copies of these fields sort
    // faster than pointers to the interrupts.
    struct Entry { int64_t t0, t1; uint32_t cpu, index; };
    std::vector<Entry> order;
    order.reserve(interrupts.size());
    for (Interrupt& interrupt : interrupts)
    {
        interrupt.nested = 0;
        order.push_back({ interrupt.t0, interrupt.t1, interrupt.cpu, (uint32_t)order.size() });
    }
    std::ranges::sort(order, [](const Entry& a, const Entry& b) { return std::tie(a.cpu, a.t0, b.t1) < std::tie(b.cpu, b.t0, a.t1); });

    std::vector<Entry> open;
    for (const Entry& current : order)
    {
        while (!open.empty() && (open.back().cpu != current.cpu || open.back().t1 < current.t1)) open.pop_back();
        // Only the innermost container: it was already subtracted from the outer ones.
        if (!open.empty()) interrupts[open.back().index].nested += current.t1 - current.t0;
        open.push_back(current);
    }
    // A damaged trace may have partial overlaps; own time is never negative.
    for (Interrupt& interrupt : interrupts) interrupt.nested = std::min(interrupt.nested, interrupt.t1 - interrupt.t0);
}

void flagSamplesInInterrupts(std::vector<Sample>& samples, const std::vector<Interrupt>& interrupts)
{
    struct Busy { int64_t t0, t1; };
    std::unordered_map<uint32_t, std::vector<Busy>> busyByCpu;
    for (const Interrupt& interrupt : interrupts) busyByCpu[interrupt.cpu].push_back({ interrupt.t0, interrupt.t1 });

    for (auto& [cpu, busy] : busyByCpu)
    {
        // Merge overlaps so that each sample only needs one interval checked.
        std::ranges::sort(busy, {}, &Busy::t0);
        size_t merged = 0;
        for (const Busy& current : busy)
        {
            if (merged && current.t0 <= busy[merged - 1].t1) busy[merged - 1].t1 = std::max(busy[merged - 1].t1, current.t1);
            else busy[merged++] = current;
        }
        busy.resize(merged);
    }

    for (Sample& sample : samples)
    {
        auto it = busyByCpu.find(sample.cpu);
        if (it == busyByCpu.end()) continue;
        auto next = std::ranges::upper_bound(it->second, sample.time, {}, &Busy::t0);
        sample.inInterrupt = next != it->second.begin() && sample.time <= std::prev(next)->t1;
    }
}
}

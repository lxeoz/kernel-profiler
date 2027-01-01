#pragma once
#include "analysis/counter_totals.h"
#include "analysis/event_costs.h"
#include "gui/views/functions_scope.h"

// What the Hardware view shows, calculated in the background.
namespace kprof::gui
{
struct WorkRow
{
    uint32_t index = 0;                         // of a process, a thread or a CPU
    double ticks = 0;                           // of running time
    std::optional<WorkFigures> figures;         // empty if too little of that time was counted
    CounterTotals totals;
};

struct FrameWorkRow
{
    uint32_t frame = 0;                         // index into Graphics::frames
    int64_t length = 0;                         // from one Present to the next
    WorkFigures figures;                        // of the presenting thread
};

struct HardwareData
{
    Scope scope;                                // what it was calculated for
    CounterTotals total;
    std::optional<WorkFigures> figures;         // of all of it
    std::vector<WorkRow> owners;                // processes, or the threads of the chosen one
    std::vector<WorkRow> cpus;
    std::vector<EventCost> code;
    uint64_t events = 0, cpuSamples = 0;        // the totals for the shares of `code`
    std::vector<FrameWorkRow> frames;               // of the chosen program, or of the one that presents frames
    uint32_t presenter = kNoIndex;
    WorkFigures usualFrame;                     // medians
};
HardwareData calculateHardware(const AnalysisContext& context, const Scope& scope, std::stop_token stop);
}

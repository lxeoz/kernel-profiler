#include "gui/views/network_data.h"
#include "analysis/program_choice.h"
#include "gui/views/functions_scope.h"

#include <algorithm>

namespace kprof::gui
{
namespace
{
// Points of the chart. If they were shorter, each one would hold one packet or none, and the rate would say nothing.
constexpr size_t kMostPoints = 360;
constexpr double kShortestPoint = 0.05;         // seconds

// The chart covers at least a second, because a shorter range hardly has any packets.
TimeRange chartRange(const Trace& trace, TimeRange range)
{
    const int64_t missing = trace.frequency - range.length();
    if (missing <= 0) return range;
    const TimeRange wider{ std::max(trace.start, range.t0 - missing / 2), std::min(trace.end, range.t1 + missing / 2) };
    return wider.empty() ? TimeRange{ trace.start, trace.start + 1 } : wider;
}
}

NetworkData networkData(const Trace& trace, const NetworkKey& key, std::stop_token stop)
{
    NetworkData data{ .key = key, .shown = chartRange(trace, key.range) };
    const TimeRange limits = eventLimits(trace, key.range);
    NetworkScope scope{ .t0 = limits.t0, .t1 = limits.t1, .local = key.local };
    data.seconds = networkSeconds(trace, scope);
    data.programs = trafficByProgram(trace, scope, stop);
    if (stop.stop_requested()) return data;
    scope.t0 = data.shown.t0, scope.t1 = data.shown.t1;
    if (key.process) scope.processes = { *key.process };
    const double seconds = (double)data.shown.length() / (double)trace.frequency;
    data.points = trafficOverTime(trace, scope, std::clamp<size_t>((size_t)std::min(seconds / kShortestPoint, 1e6), 1, kMostPoints));
    if (key.process) data.paced = *key.process;
    else if (const ProgramChoice choice = choosePrograms(trace); choice.game()) data.paced = choice.game()->process;
    if (data.paced != kNoIndex) data.pace = incomingPace(trace, data.paced, key.local);
    return data;
}
}

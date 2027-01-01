#include "analysis/file_costs.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace kprof
{
namespace
{
constexpr size_t kStopCheckEvery = 65536;
}

std::string_view callText(FileCallKind kind)
{
    switch (kind)
    {
    case FileCallKind::Open:    return "opening";
    case FileCallKind::Read:    return "reading";
    case FileCallKind::Write:   return "writing";
    case FileCallKind::Flush:   return "storing";
    case FileCallKind::List:    return "listing";
    case FileCallKind::Query:   return "asking about";
    case FileCallKind::Change:  return "changing";
    case FileCallKind::Control: return "giving orders about";
    case FileCallKind::Close:   return "closing";
    }
    return "using";
}

std::vector<FileCost> fileCosts(const Trace& trace, const FileScope& scope, std::stop_token stop)
{
    struct Sum
    {
        FileCost cost;
        std::map<uint32_t, int64_t> byProcess;
    };
    // File, disk and flush. A file is on one disk, so the disk is only needed when the file is not known.
    std::map<std::tuple<uint32_t, uint32_t, bool>, Sum> sums;
    size_t seen = 0;
    for (uint32_t i = 0; i < trace.schedule.io.size(); ++i)
    {
        if (++seen % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        const IoOperation& io = trace.schedule.io[i];
        const uint32_t process = trace.processOf(io.thread);
        if (io.t1 < scope.t0 || io.t0 >= scope.t1 || (!scope.processes.empty() && !std::ranges::contains(scope.processes, process)) || (scope.thread && io.thread != *scope.thread)) continue;

        const bool flush = io.kind == IoKind::Flush, fault = io.kind == IoKind::HardFault;
        Sum& sum = sums[{ io.file, io.file == kNoIndex ? io.disk : kNoIndex, flush }];
        FileCost& cost = sum.cost;
        const int64_t length = io.t1 - io.t0;
        cost.file = io.file;
        cost.flush = flush;
        if (io.disk != kNoIndex) cost.disk = io.disk;
        if (length > cost.worst || cost.worstIo == kNoIndex) cost.worst = length, cost.worstIo = i;
        if (fault) ++cost.faults, cost.faultTime += length;
        else
        {
            ++cost.operations;
            cost.time += length;
            (io.kind == IoKind::Write ? cost.writtenBytes : cost.readBytes) += io.bytes;
        }
        if (process != kNoIndex) sum.byProcess[process] += length;
    }

    for (uint32_t i = 0; i < trace.fileCalls.size(); ++i)
    {
        if (++seen % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        const FileCall& call = trace.fileCalls[i];
        const uint32_t process = trace.processOf(call.thread);
        if (call.file == kNoIndex || call.t1 < scope.t0 || call.t0 >= scope.t1 || (!scope.processes.empty() && !std::ranges::contains(scope.processes, process)) || (scope.thread && call.thread != *scope.thread)) continue;
        Sum& sum = sums[{ call.file, kNoIndex, false }];
        FileCost& cost = sum.cost;
        const int64_t length = call.t1 - call.t0;
        cost.file = call.file;
        ++cost.calls;
        cost.failedCalls += call.failed;
        cost.callTime += length;
        if (length > cost.worstCall || cost.slowestCall == kNoIndex) cost.worstCall = length, cost.slowestCall = i;
        if (process != kNoIndex) sum.byProcess[process] += length;
    }

    std::vector<FileCost> costs;
    for (auto& [key, sum] : sums)
    {
        std::vector<std::pair<int64_t, uint32_t>> order;
        for (const auto& [process, ticks] : sum.byProcess) order.push_back({ -ticks, process });
        std::ranges::sort(order);
        for (const auto& [ticks, process] : order) sum.cost.processes.push_back(process);
        costs.push_back(std::move(sum.cost));
    }
    std::ranges::stable_sort(costs, std::greater{}, [](const FileCost& c) { return std::pair(std::max(c.time, c.faultTime), c.callTime); });
    return costs;
}
}

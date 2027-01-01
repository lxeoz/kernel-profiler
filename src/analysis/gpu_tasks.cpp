#include "analysis/gpu_tasks.h"
#include "analysis/formatters.h"
#include "base/text.h"

#include <algorithm>
#include <format>

namespace kprof
{
namespace
{
constexpr std::string_view kNames[] = { "Drawing and compute", "Separate compute", "Copies", "Video", "Other work" };
constexpr std::string_view kInSentence[] = { "drawing and compute work", "separate compute work", "copying memory", "video", "other work" };
static_assert(std::size(kNames) == (size_t)GpuTask::Count && std::size(kInSentence) == std::size(kNames));
}

GpuTask gpuTaskOf(std::string_view engine)
{
    // Each driver names its engines: "Compute_0", "High Priority 3D", "Video Decode 1".
    struct Word { std::string_view text; GpuTask task; };
    constexpr Word kWords[] = { { "compute", GpuTask::Compute }, { "copy", GpuTask::Copy }, { "dma", GpuTask::Copy }, { "video", GpuTask::Video }, { "decode", GpuTask::Video },
        { "encode", GpuTask::Video }, { "3d", GpuTask::Main }, { "graphics", GpuTask::Main } };
    const std::string name = lowerCase(engine);
    for (const Word& word : kWords) if (name.contains(word.text)) return word.task;
    return GpuTask::Other;
}

std::string_view taskName(GpuTask task) { return task < GpuTask::Count ? kNames[(size_t)task] : std::string_view(); }
std::string_view taskInSentence(GpuTask task) { return task < GpuTask::Count ? kInSentence[(size_t)task] : std::string_view(); }

GpuActivity::GpuActivity(const Trace& trace, uint32_t process)
{
    std::vector<GpuTask> tasks;
    for (const GpuEngine& engine : trace.graphics.engines) tasks.push_back(gpuTaskOf(engine.name));
    for (const GpuPacket& packet : trace.graphics.packets)      // by t0
    {
        if ((process != kNoIndex && packet.process != process) || packet.t1 <= packet.t0) continue;
        estimated_ |= packet.estimated;
        add(any_, packet.t0, packet.t1);
        add(tasks_[(size_t)(packet.engine < tasks.size() ? tasks[packet.engine] : GpuTask::Other)], packet.t0, packet.t1);
    }
}

void GpuActivity::add(Ranges& ranges, int64_t t0, int64_t t1)
{
    if (!ranges.empty() && t0 <= ranges.back().t1) ranges.back().t1 = std::max(ranges.back().t1, t1);
    else ranges.push_back({ t0, t1 });
}

int64_t GpuActivity::within(const Ranges& ranges, int64_t t0, int64_t t1)
{
    int64_t total = 0;
    for (auto it = std::ranges::upper_bound(ranges, t0, {}, &Range::t1); it != ranges.end() && it->t0 < t1; ++it)
        total += std::min(t1, it->t1) - std::max(t0, it->t0);
    return total;
}

GpuTaskTimes GpuActivity::tasksWithin(int64_t t0, int64_t t1) const
{
    GpuTaskTimes times;
    for (size_t i = 0; i < times.size(); ++i) times[i] = tasks_[i].empty() ? -1 : within(tasks_[i], t0, t1);
    return times;
}

std::string grownTasksText(const Trace& trace, const GpuTaskTimes& slow, const GpuTaskTimes& usual, bool atMost)
{
    constexpr double kLeastMs = 0.3, kPart = 0.2;      // kPart: of the total growth
    struct Grown { GpuTask task; int64_t more; };
    std::vector<Grown> grown;
    int64_t total = 0;
    auto moreOf = [&](GpuTask task) { return std::max<int64_t>(slow[(size_t)task] - std::max<int64_t>(usual[(size_t)task], 0), 0); };
    for (size_t i = 0; i < slow.size(); ++i)
        if (const int64_t more = moreOf((GpuTask)i) - ((GpuTask)i == GpuTask::Compute ? moreOf(GpuTask::Main) : 0); more > 0) grown.push_back({ (GpuTask)i, more }), total += more;
    std::erase_if(grown, [&](const Grown& g) { return trace.ms(g.more) < kLeastMs || (double)g.more < kPart * (double)total; });
    std::ranges::sort(grown, std::greater{}, &Grown::more);
    std::string text;
    for (const Grown& g : grown)
        text += std::format("{}{}: {}{} instead of {}", text.empty() ? "What grew was " : ", and ", taskInSentence(g.task), atMost ? "at most " : "",
            timeText(trace, slow[(size_t)g.task]), timeText(trace, std::max<int64_t>(usual[(size_t)g.task], 0)));
    return text.empty() ? text : text + ".";
}
}

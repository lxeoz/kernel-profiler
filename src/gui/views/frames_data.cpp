#include "gui/views/frames_data.h"
#include "analysis/frame_text.h"
#include "gui/views/table_text.h"

#include <algorithm>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr size_t kMostModes = 6;

Fact factOf(Figure figure, std::string value, std::string unit = {})
{
    return { std::string(figureName(figure)), std::move(value), std::move(unit), std::string(figureDefinition(figure)) };
}

// The top of the FPS scale. A few extremely short frames must not push the others to the bottom.
double highestFps(const Trace& trace, const FrameSeries& series, double median)
{
    std::vector<int64_t> times;
    for (const FrameFacts& frame : series.frames)
        if (frame.counts()) times.push_back(frame.time());
    if (times.empty() || median <= 0) return 0;
    const auto fast = times.begin() + (ptrdiff_t)(times.size() / 100);
    std::ranges::nth_element(times, fast);
    return std::clamp(1.15 * 1000 / trace.ms(*fast), 1.3 * 1000 / median, 2.5 * 1000 / median);
}
}

int64_t valueOf(const FrameFacts& frame, FrameValue value)
{
    switch (value)
    {
    case FrameValue::Time:    return frame.time();
    case FrameValue::Cpu:     return frame.cpuBusy;
    case FrameValue::Gpu:     return frame.gpuBusy;
    case FrameValue::Latency: return frame.latency;
    case FrameValue::Input:   return frame.input;
    case FrameValue::Motion:  return frame.motionError;
    default:                  return -1;
    }
}

std::vector<FrameBlock> blocksOf(std::span<const FrameFacts> frames)
{
    std::vector<FrameBlock> blocks(frames.size() / FrameBlock::kSize);
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        FrameBlock& block = blocks[i];
        const auto own = frames.subspan(i * FrameBlock::kSize, FrameBlock::kSize);
        block.firstEnd = own.front().window.t1;
        block.lastEnd = own.back().window.t1;
        for (const FrameFacts& frame : own)
        {
            block.allCount &= frame.counts();
            block.limited[(size_t)frame.limit] += frame.time();
            for (size_t value = 0; value < block.values.size(); ++value)
            {
                const int64_t ticks = valueOf(frame, (FrameValue)value);
                if (ticks < 0) continue;
                FrameBlock::Extent& extent = block.values[value];
                extent.low = extent.low < 0 ? ticks : std::min(extent.low, ticks);
                extent.high = std::max(extent.high, ticks);
                extent.last = ticks;
            }
        }
    }
    return blocks;
}

const FrameFacts* findFrame(const FrameSeries& series, uint32_t frame)
{
    auto index = [](const FrameFacts& f) { return f.window.frame; };
    const auto found = std::ranges::lower_bound(series.frames, frame, {}, index);
    return found != series.frames.end() && index(*found) == frame ? &*found : nullptr;
}

std::string fpsText(double fps) { return std::format("{:.{}f}", fps, fps < 100 ? 1 : 0); }

std::vector<Fact> mainFigures(const FrameStats& stats)
{
    std::vector<Fact> facts{ factOf(Figure::AverageFps, fpsText(stats.averageFps)) };
    if (stats.low1) facts.push_back(factOf(Figure::Low1, fpsText(*stats.low1), "FPS"));
    if (stats.low01) facts.push_back(factOf(Figure::Low01, fpsText(*stats.low01), "FPS"));
    facts.push_back({ "Typical frame", std::format("{:.1f}", stats.time.median), "ms", std::string(figureDefinition(Figure::Median)) });
    facts.push_back(factOf(Figure::Variation, std::format("{:.2f}", stats.variation), "ms"));
    facts.push_back({ "Stutters", formatCount(stats.stutters), "", "Frames that took clearly longer than the ones around them. What caused each one is in Stutters." });
    if (stats.latency.count) facts.push_back(factOf(Figure::Latency, std::format("{:.0f}", stats.latency.average), "ms"));
    if (stats.input.count) facts.push_back(factOf(Figure::Input, std::format("{:.0f}", stats.input.average), "ms"));
    return facts;
}

std::vector<Fact> timeFigures(const FrameStats& stats)
{
    std::vector<Fact> facts{ factOf(Figure::Median, formatMs(stats.time.median)), factOf(Figure::P95, formatMs(stats.time.p95)), factOf(Figure::P99, formatMs(stats.time.p99)),
        factOf(Figure::Worst, formatMs(stats.time.worst)) };
    for (const SlowShare& slower : stats.slower)
        if (slower.frames) facts.push_back({ std::format("Below {} FPS", slower.fps), formatPercent(slower.time, 1) + " of the time", "", std::format("{} frames came slower than that.", formatCount(slower.frames)) });
    return facts;
}

std::vector<Fact> averageFigures(const FrameStats& stats)
{
    std::vector<Fact> facts;
    if (stats.cpu.count) facts.push_back(factOf(Figure::Cpu, formatMs(stats.cpu.average)));
    if (stats.gpu.count) facts.push_back(factOf(Figure::Gpu, (stats.gpuAtMost ? "at most " : "") + formatMs(stats.gpu.average)));
    for (GpuTask task : tasksToTell(stats))
        facts.push_back({ "GPU, " + std::string(taskInSentence(task)), formatMs(stats.gpuTasks[(size_t)task].average), "",
            "By the part of the graphics card that did it. They can overlap. Many cards draw and compute in the same part, and Windows does not tell one from the other." });
    if (stats.latency.count) facts.push_back(factOf(Figure::Latency, formatMs(stats.latency.average)));
    if (stats.input.count) facts.push_back(factOf(Figure::Input, formatMs(stats.input.average)));
    if (stats.motion.count) facts.push_back(factOf(Figure::Motion, formatMs(stats.motion.average)));
    for (size_t part = 0; part < stats.parts.size(); ++part)
        if (stats.parts[part].count) facts.push_back({ std::string(partName((GamePart)part)), formatMs(stats.parts[part].average), "", "What the game itself says of its frames, as those with NVIDIA Reflex do. The parts of one frame can overlap with those of the next." });
    if (stats.displayKnown) facts.push_back(factOf(Figure::Dropped, formatPercent((double)stats.dropped, (double)stats.displayKnown)));
    return facts;
}

std::vector<std::string> screenLines(const Trace& trace, const FrameStats& stats)
{
    std::vector<std::string> lines;
    if (const std::string sync = syncText(stats); !sync.empty()) lines.push_back(sync + ".");
    if (stats.refreshHz) lines.push_back(stats.mainScreen ? std::format("The main screen refreshed {:.0f} times per second.", *stats.refreshHz) : std::format("The screen refreshed {:.0f} times per second.", *stats.refreshHz));
    if (stats.modes.size() == 1)
    {
        lines.push_back(std::string(modeText(stats.modes[0].mode)) + ", all the time.");
        return lines;
    }
    for (size_t i = 0; i < std::min(kMostModes, stats.modes.size()); ++i)
        lines.push_back(std::format("From {:.2f} s: {} ({} frames)", trace.ms(stats.modes[i].t0 - trace.start) / 1000, modeText(stats.modes[i].mode), formatCount(stats.modes[i].frames)));
    if (stats.modes.size() > kMostModes) lines.push_back(std::format("And {} more changes.", formatCount(stats.modes.size() - kMostModes)));
    return lines;
}

std::string figuresText(const Trace& trace, const FramesData& data, const FrameStats& stats, std::string_view scope)
{
    std::string out = oneLine(scope) + std::format(" · {} {}\n", formatCount(stats.frames), stats.frames == 1 ? "frame" : "frames");
    auto add = [&](const std::vector<Fact>& facts) {
        for (const Fact& fact : facts) out += std::format("{}: {}{}{}\n", fact.label, fact.value, fact.unit.empty() ? "" : " ", fact.unit);
    };
    auto title = [&](std::string_view text) { out += std::format("\n{}\n", text); };
    add(mainFigures(stats));
    const LimitText limit = limitText(stats, data.series);
    title("What limits it: " + limit.title);
    out += limit.detail + "\n";
    if (const std::string generated = generationText(data.generation); !generated.empty()) out += generated + "\n";
    title(kTimesTitle);
    add(timeFigures(stats));
    title(kAveragesTitle);
    add(averageFigures(stats));
    if (!stats.latency.count) out += std::string(kNoLatency) + "\n";
    if (const std::vector<std::string> lines = screenLines(trace, stats); !lines.empty())
    {
        title(kScreenTitle);
        for (const std::string& line : lines) out += line + "\n";
    }
    return out;
}

SharedFrames framesData(const AnalysisContext& context, uint32_t process, uint64_t swapChain, std::stop_token stop)
{
    const Trace& trace = context.trace();
    auto data = std::make_shared<FramesData>();
    const FrameBlameOptions options{ .process = process, .programs = &context.programs() };
    const auto sequences = judgeFrames(trace, options);
    const auto sequence = std::ranges::find(sequences, swapChain, &FrameSequence::swapChain);
    if (sequence == sequences.end()) return data;
    data->series = measureFrameSeries(trace, *sequence, &context.names(), stop);
    data->blocks = blocksOf(data->series.frames);
    for (uint32_t i = 0; i < data->series.frames.size(); ++i)
        if (data->series.frames[i].window.verdict == FrameVerdict::Slow) data->slow.push_back(i);
    if (stop.stop_requested()) return data;
    if (!data->slow.empty()) data->causes = slowCauses(blameJudged(trace, sequences, &context.names(), options));
    for (uint32_t i : data->slow)
        if (const auto cause = data->causes.find(data->series.frames[i].window.frame); cause != data->causes.end()) ++data->byCause[(size_t)cause->second];
    data->generation = detectFrameGeneration(trace, process);
    data->whole = frameStats(trace, data->series);
    data->highestFps = highestFps(trace, data->series, data->whole.time.median);
    return data;
}
}

#include "gui/views/overview_data.h"
#include "analysis/pc_use.h"
#include "analysis/diagnosis_text.h"
#include "analysis/frame_text.h"
#include "gui/views/table_text.h"

#include <algorithm>
#include <format>

namespace kprof::gui
{
GameStudy studyPicked(const AnalysisContext& context, const std::optional<Document::ProgramPick>& picked, std::stop_token stop)
{
    if (!picked) return studyGame(context.trace(), context.names(), kNoIndex, stop, {}, &context.programs());
    return studyGame(context.trace(), context.names(), picked->process, stop, picked->swapChain, &context.programs());
}

OverviewData studyOverview(const AnalysisContext& context, const std::optional<Document::ProgramPick>& picked, std::stop_token stop)
{
    return overviewFrom(context.trace(), context.usage(), studyPicked(context, picked, stop), context.names(), stop);
}

OverviewData overviewFrom(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop)
{
    OverviewData data{ .process = study.process, .findings = findWhatStandsOut(trace, usage, study, namer, stop), .settings = pcSettings(trace, study.process) };
    if (!study.hasFrames()) return data;
    data.onDemand = study.series[study.main].onDemand;
    data.stats = study.stats;
    if (!data.onDemand) data.names = kernelNamesNote(study.frames());
    data.slowFrames = study.frames().slow.size();
    for (const SlowFrame& slow : study.frames().slow) data.lost += slow.excess;
    data.unexplained = std::min(study.frames().unexplained, data.lost);
    data.generatedCounted = study.generation.state == GenerationState::Yes && !study.generation.toldApart;
    if (!data.onDemand) data.chart = gameChart(trace, study, namer);
    return data;
}

std::vector<Fact> keyFigures(const OverviewData& data)
{
    const FrameStats& stats = data.stats;
    std::vector<Fact> facts;
    if (!stats.frames || data.onDemand) return facts;
    auto add = [&](Figure which, std::string value, const char* unit) { facts.push_back({ std::string(figureName(which)), std::move(value), unit, std::string(figureDefinition(which)) }); };
    add(Figure::AverageFps, std::format("{:.0f}", stats.averageFps), "");
    if (stats.low1) add(Figure::Low1, std::format("{:.0f}", *stats.low1), "FPS");
    add(Figure::Median, std::format("{:.1f}", stats.time.median), "ms");
    facts.push_back({ std::string(kPlainP99), std::format("{:.1f}", stats.time.p99), "ms", std::string(figureDefinition(Figure::P99)) });
    add(Figure::Worst, std::format("{:.1f}", stats.time.worst), "ms");
    facts.push_back({ "Slow frames", formatCount(data.slowFrames), {}, "Each took " + slowRuleText() + "." });
    if (stats.latency.count) facts.push_back({ "Median latency", std::format("{:.1f}", stats.latency.median), "ms", std::string(figureDefinition(Figure::Latency)) });
    return facts;
}

std::string summaryText(const Findings& findings, std::span<const Fact> figures)
{
    std::string out = oneLine(findings.title) + "\n";
    if (!findings.summary.empty()) out += oneLine(findings.summary) + "\n";
    if (!figures.empty()) out += "\n";
    for (const Fact& fact : figures) out += fact.label + ": " + fact.value + (fact.unit.empty() ? "" : " " + fact.unit) + "\n";
    auto list = [&](FindingTone tone, std::string_view title) {
        if (!findings.count(tone)) return;
        out += "\n";
        if (!title.empty()) out += std::string(title) + "\n";
        for (const Finding& finding : findings.list)
        {
            if (finding.tone != tone) continue;
            out += "- " + oneLine(finding.title) + ". " + oneLine(finding.cost);
            // The text may be read by others, and without this they would take a hint as a fact.
            if (const std::string_view label = doubtLabel(finding); !label.empty()) out += std::format(" {}.", label);
            if (!finding.doubt.empty()) out += " " + oneLine(finding.doubt);
            out += "\n";
        }
    };
    list(FindingTone::Hurts, "What cost the time");
    // The readers of the text also need to know what the capture cannot say.
    list(FindingTone::Capture, {});
    return out;
}
}

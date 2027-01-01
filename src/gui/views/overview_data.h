#pragma once
#include "analysis/findings.h"
#include "analysis/kernel_names.h"
#include "gui/views/overview_chart.h"
#include "gui/widgets.h"
#include "session/document.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

// What Overview says about the game, calculated in the background. The full study of the frames takes a
// lot of memory, so only what is shown is kept.
namespace kprof::gui
{
struct OverviewData
{
    uint32_t process = kNoIndex;        // the game
    Findings findings;
    KernelNamesNote names;              // it is also one of the findings, for the outputs that only have those
    bool onDemand = false;
    FrameStats stats;                   // frames = 0 if there is nothing to measure
    size_t slowFrames = 0;
    int64_t lost = 0, unexplained = 0;  // ticks lost in all the slow frames, and how many of them have no explanation
    bool generatedCounted = false;      // frame generation was on, and its frames could not be separated from the others
    GameChart chart;
    std::vector<std::pair<std::string, std::string>> settings;      // of the PC, with the graphics card and the screen that the game used
};
// picked: the program to study; if empty, the game, if there is one.
GameStudy studyPicked(const AnalysisContext& context, const std::optional<Document::ProgramPick>& picked, std::stop_token stop);
OverviewData overviewFrom(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop);
OverviewData studyOverview(const AnalysisContext& context, const std::optional<Document::ProgramPick>& picked, std::stop_token stop);

std::vector<Fact> keyFigures(const OverviewData& data);        // about the frames; empty if there is nothing to measure
// What stands out, the figures and what cost time, as text to paste in a chat.
std::string summaryText(const Findings& findings, std::span<const Fact> figures);
}

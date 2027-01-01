#pragma once
#include "analysis/cause_group.h"
#include "analysis/report_scope.h"
#include "gui/views/overview_data.h"

#include <optional>
#include <string>
#include <vector>

// What the image of the result says, with the words and figures of Overview. card_picture draws it.
namespace kprof::gui
{
struct CardFigure
{
    std::string label, value, unit;
};

struct CardCause
{
    std::string title;
    std::string doubt;                  // "Likely"; empty if it is certain
    std::string lost;                   // "345 ms"
    std::string everyFrame;             // "0.20 ms per frame"
    std::optional<CauseGroup> group;
};

// Everything in it can be made public: it has no private names, and no programs other than the ones allowed.
struct ResultCard
{
    std::string problem;                // why there is no image; then the other fields are empty
    std::string game, verdict;
    std::vector<std::string> warnings;  // about the capture, which affect how to read everything else
    std::vector<std::string> remarks;   // about what the figures include
    std::vector<CardFigure> figures;
    std::vector<CardCause> causes;      // the ones that Overview puts first
    std::string rest;                   // the causes left out and the time without an explanation; empty if they are negligible
    std::string hardware;               // "Processor · graphics card"
    std::string day;                    // of the recording, by the clock of this PC; empty if it is not known
    GameChart chart;
};

struct CardOptions
{
    // Relevant allows the game and the programs behind the causes that are shown.
    NamedPrograms programs = NamedPrograms::Relevant;
    std::vector<std::string> privateWords;
};
ResultCard resultCard(const Trace& trace, const OverviewData& data, const CardOptions& options);

// Cuts the middle of the words that are too long: "ntoskr…rnel.exe".
std::string withShortWords(std::string_view text, size_t longest);
// "Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz" -> "Intel Core i7-9700K"
std::string plainProcessorName(std::string_view name);
}

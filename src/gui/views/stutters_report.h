#pragma once
#include "analysis/diagnosis_text.h"
#include "analysis/findings.h"
#include "analysis/kernel_names.h"
#include "session/document.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

// What the Stutters view shows, calculated in the background. It includes the texts, so that drawing
// only has to place them.
namespace kprof::gui
{
// One cause as it was measured, with all the time it took. An entry of SequenceReport::costs groups several.
struct CauseRow
{
    static constexpr size_t kTooSmall = SIZE_MAX;
    CauseId id;
    size_t cost = kTooSmall;                // index of its group in SequenceReport::costs
    std::string title;
    std::string who;                        // short; empty if it is the presenting thread
    std::string culprit;                    // complete, with the part of each thread if there are several
    std::string meaning;                    // what such a cause is
    std::string evidence;                   // files and kind of work, if known
    std::string rhythm;
    int64_t excess = 0;
    uint32_t frames = 0;                    // the ones it contributes to
    uint32_t leading = 0;                   // the ones it is the main cause of
    std::string_view doubt;                 // "Only a hint"; empty if it is well supported
    std::string doubtHelp;                  // the reason for the doubt
};

struct FrameRow
{
    CauseId cause;                          // the main one
    std::string title, who;                 // in separate columns
    std::string label;                      // both in one: "Waited for GameThread"
    std::string help;                       // everything that is known, in lines
};

struct SequenceReport
{
    StutterVerdict verdict;
    std::vector<Finding> costs;             // the same list as in Overview
    KernelNamesNote names;
    std::vector<CauseRow> causes;           // largest excess first, including the unexplained part if there is any
    std::vector<FrameRow> frames;           // parallel to SequenceBlame::slow
};

struct StutterReport
{
    FrameBlame blame;
    std::vector<SequenceReport> sequences;  // parallel to FrameBlame::sequences
    std::vector<uint32_t> culprits;         // processes whose function names are needed
};
using SharedReport = std::shared_ptr<const StutterReport>;

SharedReport stutterReport(const AnalysisContext& context, uint32_t process, std::stop_token stop);

// The main cause of a frame as the list shows it, with the doubt if there is one. withWho: there is no column for it.
std::string mainCauseLabel(const SlowFrame& slow, const FrameRow& row, bool withWho = false);
// The given slow frames, in the same order, as a table to paste in a spreadsheet.
std::string framesTable(const Trace& trace, const SequenceBlame& blame, const SequenceReport& sequence, std::span<const uint32_t> rows);
}

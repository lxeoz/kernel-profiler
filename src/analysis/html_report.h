#pragma once
#include "analysis/report_scope.h"

#include <string>
#include <vector>

// The results of a capture in a single page to send to somebody. It has no scripts, requests nothing from the network
// and says nothing about whose PC it was.
namespace kprof
{
struct HtmlReportOptions
{
    NamedPrograms programs = NamedPrograms::Relevant;
    // The names of the Windows user and of the PC, to remove them from any text. The caller has to provide them.
    std::vector<std::string> privateWords;
    size_t rows = 12;                   // of each table
};

// If a stop is requested it returns early with an empty result.
std::string htmlReport(const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings, FrameNamer& namer,
    const HtmlReportOptions& options = {}, std::stop_token stop = {});
}

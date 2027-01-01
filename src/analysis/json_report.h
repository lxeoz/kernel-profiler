#pragma once
#include "analysis/report_scope.h"

#include <stop_token>
#include <string>
#include <vector>

// The results of a capture for other programs: the figures, what stands out and why each slow frame was late. It says
// nothing about whose PC it was, by the same rules as the page (see html_report.h).
//
// Within a version, the names of the fields and the keys ("disk", "hurts"...) do not change, though new ones can be
// added. The sentences are the ones that the program shows and can change at any time. The name of each figure includes
// its unit, and null means that the value is not known.
namespace kprof
{
constexpr std::string_view kJsonReportFormat = "kernel-profiler-report";
constexpr int kJsonReportVersion = 1;

struct JsonReportOptions
{
    NamedPrograms programs = NamedPrograms::Relevant;
    std::vector<std::string> privateWords;      // the Windows user and the PC, as in HtmlReportOptions
};

// If a stop is requested it returns early with an empty result.
std::string jsonReport(const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings, FrameNamer& namer,
    const JsonReportOptions& options = {}, std::stop_token stop = {});
}

#include "cli/findings_report.h"
#include "base/text.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>

namespace kprof::cli
{
namespace
{
constexpr size_t kLineWidth = 110;

// The first line goes after the mark, and the rest are indented to line up with it.
void printWrapped(std::string_view mark, std::string text)
{
    text = printable(std::move(text));
    std::string lead(mark);
    while (!text.empty())
    {
        size_t cut = text.size();
        if (lead.size() + text.size() > kLineWidth)
        {
            cut = text.rfind(' ', kLineWidth - lead.size());
            if (cut == std::string::npos || !cut) cut = std::min(text.find(' '), text.size());
        }
        printf("%s%s\n", lead.c_str(), text.substr(0, cut).c_str());
        text.erase(0, std::min(cut + 1, text.size()));
        lead.assign(mark.size(), ' ');
    }
}
}

void printFindings(const Findings& findings)
{
    printf("\n== What stands out ==\n");
    printWrapped("  ", findings.title + ".");
    printWrapped("  ", findings.summary);
    size_t number = 0;
    for (const Finding& finding : findings.list)
    {
        const bool hurts = finding.tone == FindingTone::Hurts;
        const std::string_view sure = hurts && finding.confidence == Confidence::High ? confidenceText(finding.confidence) : doubtLabel(finding);
        printf("\n");
        printWrapped(hurts ? std::format("  {}. ", ++number) : finding.tone == FindingTone::Note ? "  (i) " : "  (!) ", finding.title);
        printWrapped("     ", finding.cost + (sure.empty() ? "" : std::format(" {}.", sure)));
        for (const std::string& text : finding.evidence) printWrapped("     - ", text);
        if (!finding.doubt.empty()) printWrapped("     ? ", finding.doubt);
    }
}

Result<void> writeFindingsCsv(const std::filesystem::path& file, const Findings& findings)
{
    std::ofstream out(file, std::ios::binary);
    out << "kind,tone,confidence,lost_ms,harm_ms,slow_frames,title,cost\n";
    for (const Finding& f : findings.list)
        out << std::format("{},{},{},{:.2f},{:.2f},{},{},{}\n", findingKey(f.kind), toneKey(f.tone), quoted(std::string(confidenceText(f.confidence))), f.lostMs, f.harm, f.frames, quoted(f.title), quoted(f.cost));
    out.close();
    if (!out) return fail("Could not write " + narrow(file.wstring()));
    return {};
}
}

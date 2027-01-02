#include "cli/event_report.h"
#include "analysis/diagnosis_text.h"
#include "analysis/process_label.h"
#include "cli/printable.h"

#include <cstdio>

namespace kprof::cli
{
namespace
{
void printRow(const Trace& trace, const PcEvent& event)
{
    const std::string near = nearFrameText(trace, event);
    printf("  %9.3f  %s%s%s\n", trace.ms(event.time - trace.start) / 1000, printable(pcEventText(trace, event)).c_str(), near.empty() ? "" : ": ", near.c_str());
}
}

void printEvents(const Trace& trace, std::span<const PcEvent> events, size_t rows)
{
    if (events.empty())
    {
        printf("No program opened or closed while recording, and no moment was marked.\n");
        return;
    }
    // The marks are what the user took the trouble to point out, so none of them is ever left out.
    size_t others = 0;
    printf("\n== What happened meanwhile ==\n  %9s  %s\n", "second", "what");
    for (const PcEvent& event : events)
    {
        if (event.kind != PcEventKind::Marked && ++others > rows) continue;
        printRow(trace, event);
    }
    if (others > rows) printf("  ... and %s more (-n shows more rows)\n", countText(others - rows, "program", "programs").c_str());
    printf("\nThat two things happened at the same time does not prove that one caused the other.\n");
}

void printThreadEvents(const Trace& trace, uint32_t process, std::span<const PcEvent> events, size_t rows)
{
    if ((!trace.priorities.recorded && !trace.priorities.multimediaRecorded) || process >= trace.processes.size()) return;
    printf("\n== Priorities set in %s ==\n", printable(processLabelWithPid(trace.processes[process])).c_str());
    if (events.empty()) printf("  None while recording.\n");
    else printf("  %9s  %s\n", "second", "what");
    for (const PcEvent& event : events.first(std::min(rows, events.size()))) printRow(trace, event);
    if (events.size() > rows) printf("  ... and %s more (-n shows more rows)\n", countText(events.size() - rows, "change", "changes").c_str());
    if (trace.priorities.multimediaRecorded) printf("  Windows only tells when a thread joins or leaves MMCSS: others may have joined before the recording.\n");
}
}

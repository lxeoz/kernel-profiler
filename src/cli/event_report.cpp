#include "cli/event_report.h"
#include "analysis/diagnosis_text.h"
#include "cli/printable.h"

#include <cstdio>

namespace kprof::cli
{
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
        const std::string near = nearFrameText(trace, event);
        printf("  %9.3f  %s%s%s\n", trace.ms(event.time - trace.start) / 1000, printable(pcEventText(trace, event)).c_str(), near.empty() ? "" : ": ", near.c_str());
    }
    if (others > rows) printf("  ... and %s more (-n shows more rows)\n", countText(others - rows, "program", "programs").c_str());
    printf("\nThat two things happened at the same time does not prove that one caused the other.\n");
}
}

#pragma once
#include "analysis/findings.h"
#include "gui/view.h"

// What stands out in the capture, as a list that leads to the evidence.
namespace kprof::gui
{
// Goes to the view with the evidence, with the frame, thread or driver in question selected.
void showEvidence(ViewContext& context, const Evidence& evidence);

// Whether the list has a row for it. The missing names of the functions of Windows do not: they have a notice above the list.
bool isListed(const Finding& finding);

void drawHeadline(const Findings& findings, float width);
// drawFindings has what cost time or limits what can be said, and drawNotes what is only good to know. They return
// whether the user clicked a link to the list of programs, which is in the same view.
bool drawFindings(ViewContext& context, const Findings& findings);
bool drawNotes(ViewContext& context, const Findings& findings);
}

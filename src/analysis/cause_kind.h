#pragma once
#include "analysis/cause_evidence.h"
#include "analysis/findings.h"

#include <optional>
#include <string>

// Which finding a cause belongs to. Causes are grouped by what a person can do about them, not by how they were
// measured. The findings of a capture and the summary of a session both use it, so they give the same thing the same name.
namespace kprof
{
// Whether the game itself is behind it. home: the game, in Trace::processes.
bool isOwnCause(uint32_t home, CauseCategory category, uint32_t process, uint32_t thread);

FindingKind kindOf(CauseCategory category, SegmentKind what, bool own);
// What the code was doing says more than which thread ran it, except when another program or a driver took the CPU:
// then what matters is who did.
FindingKind kindOf(const std::optional<Recognition>& recognized, FindingKind otherwise);

// Causes of the same kind go into one finding only if this is also equal. Only valid within a capture.
std::string groupOf(const Trace& trace, FindingKind kind, uint32_t process, Frame routine, SegmentKind what);
}

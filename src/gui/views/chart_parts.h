#pragma once
#include "gui/widgets.h"
#include "gui/theme.h"

#include <optional>
#include <string>

// What the small charts of several views have in common.
namespace kprof::gui
{
ImVec2 smallSize(const std::string& value);
void drawSmall(ImDrawList* list, ImVec2 at, ImU32 color, const std::string& value);

// How many slow frames each family of causes made late, with its color. Continues in the same line.
void causeLegend(const CauseTally& frames);
// The same as buttons. Clicking one highlights only its slow frames in the chart below; clicking it again restores all of them.
void causeFilter(const CauseTally& frames, std::optional<CauseGroup>& lit, float width);
}

#include "gui/views/chart_parts.h"

#include <cmath>
#include <utility>
#include <format>

namespace kprof::gui
{
ImVec2 smallSize(const std::string& value)
{
    ImGui::PushFont(nullptr, kSmallSize);
    ImVec2 size = ImGui::CalcTextSize(value.c_str());
    ImGui::PopFont();
    return size;
}

void drawSmall(ImDrawList* list, ImVec2 at, ImU32 color, const std::string& value)
{
    ImGui::PushFont(nullptr, kSmallSize);
    list->AddText({ std::round(at.x), std::round(at.y) }, color, value.c_str());
    ImGui::PopFont();
}

void causeLegend(const CauseTally& frames)
{
    bool first = true;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        if (!frames[i]) continue;
        const std::string label = std::format("{} {}", causeGroupTitle((CauseGroup)i), formatCount(frames[i]));
        if (!std::exchange(first, false)) ImGui::SameLine(0, px(18));
        if (px(16) + ImGui::CalcTextSize(label.c_str()).x > ImGui::GetContentRegionAvail().x) ImGui::NewLine();
        legendItem(causeColor((CauseGroup)i), label.c_str());
    }
}

void causeFilter(const CauseTally& frames, std::optional<CauseGroup>& lit, float width)
{
    if (lit && !frames[(size_t)*lit]) lit.reset();
    const Palette& p = palette();
    const float pad = px(8), swatch = px(8), gap = px(7), between = px(2), height = ImGui::GetTextLineHeight() + px(8);
    // Moved to the left, so that the color samples and not the buttons around them line up with the content.
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 at{ origin.x - pad, origin.y };
    const std::optional<CauseGroup> before = lit;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        if (!frames[i]) continue;
        const CauseGroup group = (CauseGroup)i;
        const std::string label = std::format("{} {}", causeGroupTitle(group), formatCount(frames[i]));
        const ImVec2 size{ pad * 2 + swatch + gap + ImGui::CalcTextSize(label.c_str()).x, height };
        if (at.x > origin.x && at.x + size.x - pad > origin.x + width) at = { origin.x - pad, at.y + height + between };
        ImGui::SetCursorScreenPos(at);
        ImGui::PushID((int)i);
        const bool chosen = before == group, faint = before && !chosen;
        if (actionArea("cause", size)) lit = chosen ? std::nullopt : std::optional(group);
        ImGui::PopID();
        const bool over = ImGui::IsItemHovered();
        tooltip(chosen ? "Click to bring back the slow frames of the other causes." : "Click to see only the slow frames of this cause.");
        ImDrawList* list = ImGui::GetWindowDrawList();
        if (chosen || over) list->AddRectFilled(at, { at.x + size.x, at.y + size.y }, chosen ? p.fieldPressed : p.field, px(kFieldRounding));
        list->AddCircleFilled({ at.x + pad + swatch / 2, at.y + height / 2 + px(0.5f) }, swatch / 2, withAlpha(causeColor(group), faint && !over ? 0.4f : 1.0f));
        list->AddText({ at.x + pad + swatch + gap, at.y + px(4) }, chosen || over ? p.text : withAlpha(p.muted, faint ? 0.7f : 1.0f), label.c_str());
        at.x += size.x + between;
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({ width, at.y + height - origin.y });
}
}

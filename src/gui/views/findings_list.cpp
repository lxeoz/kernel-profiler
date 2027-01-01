#include "gui/views/findings_list.h"
#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <utility>

namespace kprof::gui
{
namespace
{
constexpr float kReadable = 900;            // px at 96 DPI: longer lines are hard to follow

const char* viewOf(EvidencePlace place)
{
    switch (place)
    {
    case EvidencePlace::Stutters:   return "stutters";
    case EvidencePlace::Frames:     return "frames";
    case EvidencePlace::Timeline:   return "timeline";
    case EvidencePlace::Interrupts: return "interrupts";
    case EvidencePlace::Network:    return "network";
    default:                        return nullptr;
    }
}

const char* helpOf(const Evidence& evidence)
{
    switch (evidence.place)
    {
    case EvidencePlace::Stutters:   return "Opens Stutters with only these frames in the list, and the worst of them explained step by step.";
    case EvidencePlace::Frames:     return evidence.t1 > evidence.t0 ? "Opens Frames at the worst moment, with the figures of that part only." : "Opens Frames, with the figures of all of them.";
    case EvidencePlace::Timeline:   return "Opens the timeline where this happened.";
    case EvidencePlace::Interrupts: return "Opens the list of interrupts (DPC and ISR) with this driver selected.";
    case EvidencePlace::Network:    return "Opens Network, with the traffic of this program over time.";
    default:                        return "Goes to the list of programs below.";
    }
}

// Less visible than link(), because every row has one and the titles are more important.
bool rowLink(const char* label, bool rowOver)
{
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::CalcTextSize(label);
    const bool pressed = actionArea(label, size);
    const bool over = ImGui::IsItemHovered();
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddText(at, over || rowOver ? palette().accent : palette().muted, label);
    if (over) list->AddRectFilled({ at.x, at.y + size.y - px(1) }, { at.x + size.x, at.y + size.y }, palette().accent);
    return pressed;
}

// Returns whether the user clicked the one to the list of programs.
bool drawLinks(ViewContext& context, const Finding& finding, bool rowOver)
{
    bool programs = false;
    if (finding.show.place != EvidencePlace::None)
    {
        if (rowLink("Show me", rowOver))
        {
            showEvidence(context, finding.show);
            programs = finding.show.place == EvidencePlace::Processes;
        }
        tooltip(helpOf(finding.show));
    }
    return programs;
}

float linksWidth(const Finding& finding)
{
    return finding.show.place != EvidencePlace::None ? ImGui::CalcTextSize("Show me").x : 0;
}

void drawDetails(const Finding& finding)
{
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(ImGui::GetContentRegionAvail().x, px(kReadable)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { ImGui::GetStyle().ItemSpacing.x, px(4) });
    for (const std::string& line : finding.evidence) text(line);
    if (!finding.doubt.empty()) mutedText(finding.doubt);
    ImGui::PopStyleVar();
    ImGui::PopTextWrapPos();
}

// Positions shared by all the rows of a list, so that they line up.
struct Columns
{
    float left = 0, right = 0;          // edges of the texts
    float bar = 0, barWidth = 0;        // a width of 0 = the list has no bars
    float links = 0, end = 0;           // where the links start and end, from the left edge
    bool beside = true;                 // false: the bar and the links go under the texts
    double most = 0;                    // ms, of the longest bar
};

Columns columnsOf(const Findings& findings, bool notes, float width)
{
    Columns c;
    float links = 0;
    bool marked = false;
    for (const Finding& f : findings.list)
    {
        if ((f.tone == FindingTone::Note) != notes || !isListed(f)) continue;
        links = std::max(links, linksWidth(f));
        marked |= f.tone != FindingTone::Note;
        if (f.tone == FindingTone::Hurts) c.most = std::max(c.most, f.lostMs);
    }
    c.left = marked ? px(20) : 0;
    c.end = width - px(28);
    // A single bar would have nothing to be compared with.
    c.barWidth = c.most > 0 && findings.count(FindingTone::Hurts) > 1 ? std::clamp(width * 0.15f, px(80), px(180)) : 0;
    c.links = c.end - links;
    // The bar stays near the texts, even in a wide window.
    c.bar = std::min(c.links - (links > 0 ? px(28) : 0) - c.barWidth, c.barWidth > 0 ? c.left + px(660) : width);
    c.right = c.bar - (c.barWidth > 0 || links > 0 ? px(24) : 0);
    c.beside = c.right - c.left >= px(300);
    if (!c.beside) c.right = c.end, c.bar = c.left;
    return c;
}

// One row of the list: what happened and what it cost. A click opens the evidence.
bool drawRow(ViewContext& context, const Finding& finding, const Columns& c, size_t index)
{
    ImGui::PushID((int)index);
    ImGuiStorage* state = ImGui::GetStateStorage();
    const ImGuiID key = ImGui::GetID("open");
    bool open = state->GetBool(key);

    const Palette& p = palette();
    const float width = ImGui::GetContentRegionAvail().x, above = px(10), between = px(2), line = ImGui::GetTextLineHeight(), out = rowReach();
    const float links = linksWidth(finding), wrap = std::max(c.right - c.left, px(80));
    const bool bar = c.barWidth > 0 && finding.tone == FindingTone::Hurts && finding.lostMs > 0;
    ImGui::PushFont(fonts().strong, 0);
    const float title = ImGui::CalcTextSize(finding.title.data(), finding.title.data() + finding.title.size(), false, wrap).y;
    ImGui::PopFont();
    // The doubt goes before the cost, so that it is seen without opening the row.
    const std::string_view doubt = doubtLabel(finding);
    const float label = doubt.empty() ? 0 : doubtTagWidth(doubt) + px(8), costWrap = std::max(wrap - label, px(80));
    const float cost = ImGui::CalcTextSize(finding.cost.data(), finding.cost.data() + finding.cost.size(), false, costWrap).y;
    const float texts = title + between + cost, height = above * 2 + texts + (c.beside || !(links > 0 || bar) ? 0 : line + px(6));

    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    // The background goes behind the contents, but the height of an open row is only known at the end, so they use separate channels.
    const bool wasOpen = open;
    if (wasOpen) { list->ChannelsSplit(2); list->ChannelsSetCurrent(1); }
    ImGui::SetNextItemAllowOverlap();
    if (actionArea("row", { width, height })) state->SetBool(key, open = !open);
    const bool over = ImGui::IsItemHovered();
    const ImVec2 below = ImGui::GetCursorScreenPos();
    if (over) list->AddRectFilled({ at.x - out, at.y }, { at.x + width + out, at.y + height }, wasOpen ? p.field : withAlpha(p.field, 0.6f), px(kFieldRounding));

    const ImVec2 mark{ at.x + px(4), at.y + above + line / 2 + px(0.5f) };
    if (finding.cause) list->AddCircleFilled(mark, px(4), causeColor(*finding.cause));
    else if (finding.tone == FindingTone::Capture) drawIcon(list, { mark.x + px(2), mark.y }, Icon::Warning, p.warning);
    else if (finding.tone == FindingTone::Hurts) list->AddCircle(mark, px(4), p.unexplained, 0, px(1.5f));
    drawArrow(list, { at.x + width - px(6), at.y + above + texts / 2 }, open, over ? p.text : p.waiting);

    list->AddText(fonts().strong, ImGui::GetFontSize(), { at.x + c.left, at.y + above }, p.text, finding.title.data(), finding.title.data() + finding.title.size(), wrap);
    const ImVec2 second{ at.x + c.left, at.y + above + title + between };
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), { second.x + label, second.y }, p.muted, finding.cost.data(), finding.cost.data() + finding.cost.size(), costWrap);
    if (!doubt.empty())
    {
        drawDoubtTag(list, second, doubt);
        if (focusedByKeys() || (over && ImGui::IsMouseHoveringRect(second, { second.x + label, second.y + line })))
            tooltip(finding.doubt.empty() ? std::string(confidenceMeaning(finding.confidence)) : std::string(confidenceMeaning(finding.confidence)) + "\n" + finding.doubt);
    }
    // The bar and the links are aligned with each other: in the middle of the texts, or in their own line.
    const float middle = c.beside ? at.y + above + texts / 2 : at.y + above + texts + px(6) + line / 2;
    if (bar)
    {
        const float x = at.x + c.bar, half = px(4), length = std::max(c.barWidth * (float)(finding.lostMs / c.most), px(2));
        const ImVec2 from{ x, std::round(middle - half) }, to{ x + c.barWidth, std::round(middle + half) };
        list->AddRectFilled(from, to, withAlpha(p.field, over ? 1 : 0.7f), px(2));
        list->AddRectFilled(from, { x + length, to.y }, finding.cause ? causeColor(*finding.cause) : p.unexplained, px(2));
        if (ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect({ from.x, from.y - half }, { to.x, to.y + half }))
            ImGui::SetTooltip("%.1f ms lost in all, next to the longest of the list.\nThe order also counts how it was lost: at once weighs more than a little in every frame.", finding.lostMs);
    }
    bool programs = false;
    if (links > 0)
    {
        ImGui::SetCursorScreenPos({ c.beside ? at.x + c.end - links : at.x + c.left + (c.barWidth > 0 ? c.barWidth + px(20) : 0), std::floor(middle - line / 2) });
        programs = drawLinks(context, finding, over);
    }
    ImGui::SetCursorScreenPos(below);
    if (open)
    {
        ImGui::Dummy({ 0, px(6) });
        if (c.left > 0) ImGui::Indent(c.left);
        drawDetails(finding);
        if (c.left > 0) ImGui::Unindent(c.left);
        ImGui::Dummy({ 0, px(12) });
    }
    if (wasOpen)
    {
        list->ChannelsSetCurrent(0);
        list->AddRectFilled({ at.x - out, at.y }, { at.x + width + out, ImGui::GetCursorScreenPos().y }, p.panel, px(kFieldRounding));
        list->ChannelsMerge();
    }
    ImGui::PopID();
    return programs;
}

bool drawList(ViewContext& context, const Findings& findings, bool notes)
{
    bool programs = false, first = true;
    const Columns columns = columnsOf(findings, notes, ImGui::GetContentRegionAvail().x);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { ImGui::GetStyle().ItemSpacing.x, 0 });
    for (size_t i = 0; i < findings.list.size(); ++i)
    {
        if ((findings.list[i].tone == FindingTone::Note) != notes || !isListed(findings.list[i])) continue;
        if (!std::exchange(first, false)) hairline();
        programs |= drawRow(context, findings.list[i], columns, i);
    }
    ImGui::PopStyleVar();
    return programs;
}
}

bool isListed(const Finding& finding) { return finding.kind != FindingKind::MissingNames && finding.kind != FindingKind::LoadingNames; }

void showEvidence(ViewContext& context, const Evidence& evidence)
{
    context.select([evidence, all = TimeRange{ context.trace().start, context.trace().end }](Selection& s) {
        s.range = evidence.t1 > evidence.t0 ? TimeRange{ evidence.t0, evidence.t1 } : all;
        s.process.reset();
        s.thread.reset();
        s.cpu.reset();
        s.frame.reset();
        s.function.reset();
        s.slow.reset();
        if (evidence.process != kNoIndex && evidence.place != EvidencePlace::Interrupts) s.process = evidence.process;
        if (evidence.thread != kNoIndex) s.thread = evidence.thread;
        if (evidence.frame != kNoIndex) s.frame = evidence.frame;
        if (!evidence.function.empty()) s.function = evidence.function;
        if (!evidence.finding.empty()) s.slow = SlowFilter{ .process = evidence.process, .finding = evidence.finding };
    });
    if (const char* view = viewOf(evidence.place)) context.reveal(view);
}

void drawHeadline(const Findings& findings, float width)
{
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(width, px(kReadable)));
    ImGui::PushFont(fonts().strong, kTitleSize);
    text(withShortName(findings.title, findings.who));
    ImGui::PopFont();
    if (!findings.summary.empty()) mutedText(findings.summary);
    ImGui::PopTextWrapPos();
}

bool drawFindings(ViewContext& context, const Findings& findings) { return drawList(context, findings, false); }
bool drawNotes(ViewContext& context, const Findings& findings) { return drawList(context, findings, true); }
}

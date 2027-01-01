#include "gui/views/card_picture.h"
#include "gui/theme.h"

#include <algorithm>
#include <cmath>

namespace kprof::gui
{
namespace
{
// Pixels of the image. On a phone it is seen at about a third of its size, so no text is smaller than 26.
constexpr float kMargin = 44;
constexpr float kLeastHeight = 750, kLeastChart = 220;
constexpr float kGameSize = 32, kVerdictSize = 50, kLongVerdictSize = 38, kNoteSize = 28, kValueSize = 66, kLabelSize = 30, kCauseSize = 32, kDoubtSize = 26, kFooterSize = 26, kChartText = 26;
constexpr float kChartUnit = 1.6f;           // scale of the chart; with more, its marks would hide each other
constexpr float kNoteIndent = 38, kCauseIndent = 34, kCauseGap = 15, kDoubtPad = 9;
constexpr size_t kVerdictLines = 3, kCauseLines = 2, kHardwareLines = 2;     // the verdict ends with the share of time, which must not be cut

ImVec2 sizeOf(ImFont* font, float size, std::string_view text)
{
    const ImVec2 out = font->CalcTextSizeA(size, FLT_MAX, 0, text.data(), text.data() + text.size());
    return { std::ceil(out.x), std::ceil(out.y) };
}

// Without a list it draws nothing, so the same code measures and draws.
struct Pen
{
    ImDrawList* list = nullptr;
    float y = kMargin - 8;

    void write(ImFont* font, float size, ImVec2 at, ImU32 color, std::string_view text) const
    {
        if (list && !text.empty()) list->AddText(font, size, { std::round(at.x), std::round(at.y) }, color, text.data(), text.data() + text.size());
    }
    void line() const { if (list) list->AddRectFilled({ kMargin, std::round(y) }, { kCardWidth - kMargin, std::round(y) + 1 }, palette().grid); }
};

void drawWarningIcon(ImDrawList* list, ImVec2 center)
{
    const ImU32 color = palette().warning;
    const float a = 10;
    const ImVec2 sides[] = { { center.x, center.y - a }, { center.x + a * 1.2f, center.y + a * 0.9f }, { center.x - a * 1.2f, center.y + a * 0.9f } };
    list->AddPolyline(sides, 3, color, 2.5f, ImDrawFlags_Closed);
    list->AddLine({ center.x, center.y - a * 0.35f }, { center.x, center.y + a * 0.2f }, color, 2.5f);
    list->AddCircleFilled({ center.x, center.y + a * 0.55f }, 1.6f, color);
}

void drawNotes(Pen& pen, const std::vector<std::string>& notes, bool warnings)
{
    const Palette& p = palette();
    for (const std::string& note : notes)
        for (bool first = true; const std::string& text : cardLines(fonts().body, kNoteSize, note, kCardWidth - kMargin * 2 - (warnings ? kNoteIndent : 0), 2))
        {
            const float height = sizeOf(fonts().body, kNoteSize, text).y;
            if (warnings && first && pen.list) drawWarningIcon(pen.list, { kMargin + 13, pen.y + height / 2 });
            pen.write(fonts().body, kNoteSize, { kMargin + (warnings ? kNoteIndent : 0), pen.y }, warnings ? p.text : p.muted, text);
            pen.y += height;
            first = false;
        }
}

void drawFigures(Pen& pen, const std::vector<CardFigure>& figures)
{
    const Palette& p = palette();
    const float cell = (kCardWidth - kMargin * 2) / 3, label = sizeOf(fonts().body, kLabelSize, "0").y, value = sizeOf(fonts().strong, kValueSize, "0").y;
    // Aligns the baselines of the two sizes.
    const float down = value * 0.79f - label * 0.79f;
    for (size_t i = 0; i < figures.size(); ++i)
    {
        const CardFigure& figure = figures[i];
        const float x = kMargin + cell * (float)i;
        pen.write(fonts().body, kLabelSize, { x, pen.y }, p.muted, figure.label);
        const float room = cell - 20, wide = sizeOf(fonts().strong, kValueSize, figure.value).x;
        pen.write(fonts().strong, kValueSize, { x, pen.y + label - 6 }, p.text, figure.value);
        if (!figure.unit.empty() && wide + 12 < room) pen.write(fonts().body, kLabelSize, { x + wide + 12, pen.y + label - 6 + down }, p.muted, cardLines(fonts().body, kLabelSize, figure.unit, room - wide - 12, 1)[0]);
    }
    if (!figures.empty()) pen.y += label + value - 6;
}

// The causes that the colors of the chart stand for. It is left out if it does not fit in one line, because the list below also has most of them.
void drawLegend(const Pen& pen, const CauseTally& tally)
{
    const Palette& p = palette();
    float x = kMargin;
    for (size_t i = 0; i < tally.size(); ++i)
    {
        if (!tally[i]) continue;
        const std::string label = std::string(causeGroupTitle((CauseGroup)i));
        const ImVec2 size = sizeOf(fonts().body, kChartText, label);
        if (x + 24 + size.x > kCardWidth - kMargin) return;
        if (pen.list) pen.list->AddCircleFilled({ x + 8, pen.y + size.y / 2 + 1 }, 8, causeColor((CauseGroup)i));
        if (pen.list && (CauseGroup)i == CauseGroup::Unknown) pen.list->AddCircleFilled({ x + 8, pen.y + size.y / 2 + 1 }, 3.6f, p.surface);
        pen.write(fonts().body, kChartText, { x + 24, pen.y }, p.muted, label);
        x += 24 + size.x + 30;
    }
}

void drawCauses(Pen& pen, const std::vector<CardCause>& causes)
{
    const Palette& p = palette();
    float times = 0, doubts = 0;
    for (const CardCause& cause : causes)
    {
        times = std::max({ times, sizeOf(fonts().strong, kCauseSize, cause.lost).x, sizeOf(cause.lost.empty() ? fonts().strong : fonts().body, cause.lost.empty() ? kCauseSize : kDoubtSize, cause.everyFrame).x });
        if (!cause.doubt.empty()) doubts = std::max(doubts, sizeOf(fonts().body, kDoubtSize, cause.doubt).x + kDoubtPad * 2);
    }
    const float right = kCardWidth - kMargin, tag = right - times - 24 - doubts;
    const float height = sizeOf(fonts().body, kCauseSize, "0").y, small = sizeOf(fonts().body, kDoubtSize, "0").y;
    for (const CardCause& cause : causes)
    {
        const float x = kMargin + kCauseIndent;
        const std::vector<std::string> lines = cardLines(fonts().body, kCauseSize, cause.title, (doubts > 0 ? tag : right - times) - 24 - x, kCauseLines);
        const float top = pen.y;
        for (const std::string& line : lines) pen.write(fonts().body, kCauseSize, { x, pen.y }, p.text, line), pen.y += height;
        const ImVec2 mark{ kMargin + 11, top + height / 2 + 1 };
        if (pen.list && cause.group) pen.list->AddCircleFilled(mark, 10, causeColor(*cause.group));
        if (pen.list && (!cause.group || *cause.group == CauseGroup::Unknown)) cause.group ? pen.list->AddCircleFilled(mark, 4.5f, p.surface) : pen.list->AddCircle(mark, 9, p.unexplained, 0, 2.5f);
        if (!cause.doubt.empty())
        {
            const float wide = sizeOf(fonts().body, kDoubtSize, cause.doubt).x;
            const float left = std::round(right - times - 24 - wide - kDoubtPad * 2);
            if (pen.list) pen.list->AddRect({ left, top + 2 }, { left + wide + kDoubtPad * 2, top + height }, p.waiting, 6, 2);
            pen.write(fonts().body, kDoubtSize, { left + kDoubtPad, top + 1 + (height - small) / 2 }, p.text, cause.doubt);
        }
        const std::string& main = cause.lost.empty() ? cause.everyFrame : cause.lost;
        pen.write(fonts().strong, kCauseSize, { right - sizeOf(fonts().strong, kCauseSize, main).x, top }, p.text, main);
        if (!cause.lost.empty() && !cause.everyFrame.empty())
        {
            pen.write(fonts().body, kDoubtSize, { right - sizeOf(fonts().body, kDoubtSize, cause.everyFrame).x, top + height }, p.muted, cause.everyFrame);
            pen.y = std::max(pen.y, top + height + small);
        }
        pen.y += kCauseGap;
    }
    if (!causes.empty()) pen.y -= kCauseGap;
}

// chart: the height of the chart. Returns the height of everything.
float layOut(ImDrawList* list, const ResultCard& card, float chart)
{
    const Palette& p = palette();
    const float width = kCardWidth - kMargin * 2;
    Pen pen{ list };
    for (const std::string& line : cardLines(fonts().body, kGameSize, card.game, width, 1)) pen.write(fonts().body, kGameSize, { kMargin, pen.y }, p.muted, line);
    pen.y += sizeOf(fonts().body, kGameSize, "0").y - 4;
    const float verdict = cardLines(fonts().strong, kVerdictSize, card.verdict, width, kVerdictLines).size() < kVerdictLines ? kVerdictSize : kLongVerdictSize;
    for (const std::string& line : cardLines(fonts().strong, verdict, card.verdict, width, kVerdictLines))
    {
        pen.write(fonts().strong, verdict, { kMargin - 2, pen.y }, p.text, line);
        pen.y += sizeOf(fonts().strong, verdict, line).y;
    }
    if (!card.warnings.empty() || !card.remarks.empty()) pen.y += 6;
    drawNotes(pen, card.warnings, true);
    drawNotes(pen, card.remarks, false);
    pen.y += 22;
    drawFigures(pen, card.figures);
    pen.y += 18;
    const Pen legend = pen;
    if (!card.chart.slow.empty()) pen.y += sizeOf(fonts().body, kChartText, "0").y + 10;
    if (list)
    {
        list->AddRectFilled({ kMargin, pen.y }, { kCardWidth - kMargin, pen.y + chart }, p.panel, 12);
        drawLegend(legend, paintGameChart({ list, kChartUnit, kChartText }, card.chart, { kMargin + 14, pen.y + 12 }, { kCardWidth - kMargin - 8, pen.y + chart - 6 }));
    }
    pen.y += chart;
    if (!card.causes.empty())
    {
        pen.y += 22;
        drawCauses(pen, card.causes);
    }
    if (!card.rest.empty())
    {
        pen.y += 12;
        pen.write(fonts().body, kNoteSize, { kMargin + kCauseIndent, pen.y }, p.muted, cardLines(fonts().body, kNoteSize, card.rest, width - kCauseIndent, 1)[0]);
        pen.y += sizeOf(fonts().body, kNoteSize, "0").y;
    }
    pen.y += 22;
    pen.line();
    pen.y += 14;
    const std::string about = card.day + (card.day.empty() ? "" : " · ") + "Kernel Profiler";
    const float aboutWidth = sizeOf(fonts().body, kFooterSize, about).x, line = sizeOf(fonts().body, kFooterSize, "0").y;
    pen.write(fonts().body, kFooterSize, { kCardWidth - kMargin - aboutWidth, pen.y }, p.muted, about);
    const std::vector<std::string> hardware = cardLines(fonts().body, kFooterSize, card.hardware, width - aboutWidth - 40, kHardwareLines);
    for (size_t i = 0; i < hardware.size(); ++i) pen.write(fonts().body, kFooterSize, { kMargin, pen.y + line * (float)i }, p.text, hardware[i]);
    pen.y += line * (float)std::max<size_t>(hardware.size(), 1);
    return std::ceil(pen.y + kMargin - 18);
}
}

std::vector<std::string> cardLines(ImFont* font, float size, std::string_view text, float width, size_t most)
{
    std::vector<std::string> lines;
    while (!text.empty() && lines.size() < most)
    {
        if (sizeOf(font, size, text).x <= width) { lines.emplace_back(text); return lines; }
        const char* begin = text.data();
        const char* end = begin + text.size();
        if (lines.size() + 1 < most)
        {
            const char* cut = font->CalcWordWrapPosition(size, begin, end, width);
            if (cut == begin) break;
            std::string_view line(begin, cut);
            while (line.ends_with(' ')) line.remove_suffix(1);
            lines.emplace_back(line);
            text.remove_prefix((size_t)(cut - begin));
            while (text.starts_with(' ')) text.remove_prefix(1);
            continue;
        }
        const char* cut = begin;
        const float dots = sizeOf(font, size, "…").x + 1;
        font->CalcTextSizeA(size, std::max(width - dots, 1.0f), 0, begin, end, &cut);
        std::string_view line(begin, cut);
        while (line.ends_with(' ')) line.remove_suffix(1);
        lines.push_back(std::string(line) + "…");
        return lines;
    }
    return lines;
}

float cardHeight(const ResultCard& card) { return std::max(layOut(nullptr, card, kLeastChart), kLeastHeight); }

void CardList::Deleter::operator()(ImDrawList* list) const { delete list; }

CardList drawCard(const ResultCard& card)
{
    const float height = cardHeight(card);
    CardList out{ .height = (uint32_t)height };
    // Prepared as ImGui does for each window, but with the pixel density of the image and not of the screen.
    out.list.reset(new ImDrawList(ImGui::GetDrawListSharedData()));
    ImDrawList& list = *out.list;
    list._ResetForNewFrame();
    list._SetPixelDensity(1);
    list.PushTexture(ImGui::GetIO().Fonts->TexRef);
    list.PushClipRect({ 0, 0 }, { kCardWidth, height });
    // The space left over goes to the chart.
    layOut(&list, card, kLeastChart + height - layOut(nullptr, card, kLeastChart));
    return out;
}
}

#include "gui/widgets.h"
#include "base/text.h"

#include <imgui_internal.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace kprof::gui
{
namespace
{
std::string print(const char* format, ...)
{
    char buffer[64];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

// Thousands separated by a comma; decimals use a point.
std::string grouped(std::string number)
{
    size_t end = std::min(number.find('.'), number.size());
    size_t begin = number.starts_with('-') ? 1 : 0;
    for (size_t at = end; at > begin + 3; at -= 3) number.insert(at - 3, 1, ',');
    return number;
}
}

std::string formatCount(uint64_t value) { return grouped(std::to_string(value)); }
std::string formatMs(double ms) { return grouped(print("%.2f", ms)) + " ms"; }
std::string formatMicros(double us) { return grouped(print("%.1f", us)) + " µs"; }
std::string formatBytes(uint64_t bytes)
{
    const double mb = (double)bytes / (1 << 20);
    return mb >= 1000 ? print("%.1f GB", mb / 1024) : print("%.0f MB", std::max(mb, bytes ? 1.0 : 0.0));
}
std::string formatPercent(double part, double whole) { return print("%.2f%%", whole > 0 ? 100 * part / whole : 0); }

std::string formatDuration(const Trace& trace, int64_t ticks)
{
    double ms = trace.ms(ticks);
    if (std::abs(ms) >= 1000) return grouped(print("%.2f", ms / 1000)) + " s";
    return std::abs(ms) >= 1 ? formatMs(ms) : formatMicros(ms * 1000);
}

std::string formatTime(const Trace& trace, int64_t time) { return print("%.4f s", trace.ms(time - trace.start) / 1000); }

std::string fileName(const std::filesystem::path& file) { return narrow(file.filename().wstring()); }

std::string shortened(const std::string& text, size_t limit)
{
    if (text.size() <= limit) return text;
    // Never half a UTF-8 character.
    while (limit > 0 && ((unsigned char)text[limit] & 0xC0) == 0x80) --limit;
    return text.substr(0, limit) + "…";
}

void text(std::string_view value) { ImGui::TextUnformatted(value.data(), value.data() + value.size()); }

void coloredText(ImU32 color, std::string_view value)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    text(value);
    ImGui::PopStyleColor();
}

void mutedText(std::string_view value) { coloredText(palette().muted, value); }

void clippedText(ImDrawList* list, ImVec2 at, float width, ImU32 color, std::string_view value)
{
    // An empty view may carry a null pointer, and Dear ImGui would read from it.
    if (value.empty() || width <= 0) return;
    const char* begin = value.data();
    const char* end = begin + value.size();
    const ImVec2 size = ImGui::CalcTextSize(begin, end);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(list, at, { at.x + width, at.y + size.y }, at.x + width, begin, end, &size);
    ImGui::PopStyleColor();
}

void heading(std::string_view value)
{
    ImGui::PushFont(fonts().strong, 0);
    text(value);
    ImGui::PopFont();
}

void tooltip(std::string_view value)
{
    if (!ImGui::BeginItemTooltip()) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40);
    text(value);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

bool actionArea(const char* id, ImVec2 size)
{
    return ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
}

bool focusedByKeys() { return ImGui::IsItemFocused() && ImGui::GetIO().NavVisible; }

bool asksForMenu()
{
    return (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup)) || ImGui::IsPopupOpenRequestForItem(ImGuiPopupFlags_None, ImGui::GetItemID());
}

void explained(std::string_view help)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImRect area = ImGui::GetCurrentContext()->LastItemData.Rect;
    // The id comes from the position, because the text can change while the item has the focus.
    const ImGuiID id = window->GetIDFromPos(area.Min);
    if (!window->SkipItems && ImGui::ItemAdd(area, id)) ImGui::RenderNavCursor(area, id);
    tooltip(help);
}

void hintUnderline(ImDrawList* list, ImVec2 at, ImVec2 size)
{
    const float dot = std::max(1.0f, std::round(px(1))), step = dot * 3, y = std::floor(at.y + size.y);
    for (float x = std::floor(at.x); x + dot <= at.x + size.x; x += step) list->AddRectFilled({ x, y }, { x + dot, y + dot }, palette().waiting);
}

void hintedText(std::string_view value, std::string_view help)
{
    if (!help.empty()) hintUnderline(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), ImGui::CalcTextSize(value.data(), value.data() + value.size()));
    mutedText(value);
    if (!help.empty()) explained(help);
}

void emptyState(std::string_view title, std::string_view detail)
{
    const ImVec2 origin = ImGui::GetCursorPos(), space = ImGui::GetContentRegionAvail();
    const float wrap = std::min(space.x - px(24), px(560));
    if (wrap <= 0) return;

    ImGui::PushFont(fonts().strong, kSubtitleSize);
    ImVec2 titleSize = ImGui::CalcTextSize(title.data(), title.data() + title.size(), false, wrap);
    ImGui::PopFont();
    ImVec2 detailSize = ImGui::CalcTextSize(detail.data(), detail.data() + detail.size(), false, wrap);
    float y = origin.y + std::max(0.0f, (space.y - titleSize.y - detailSize.y - px(8)) / 2);

    auto centered = [&](std::string_view value, ImVec2 size, ImU32 color) {
        float x = origin.x + (space.x - size.x) / 2;
        ImGui::SetCursorPos({ x, y });
        ImGui::PushTextWrapPos(x + wrap);
        coloredText(color, value);
        ImGui::PopTextWrapPos();
        y += size.y + px(8);
    };
    ImGui::PushFont(fonts().strong, kSubtitleSize);
    centered(title, titleSize, palette().text);
    ImGui::PopFont();
    centered(detail, detailSize, palette().muted);
}

bool warningBanner(const char* id, std::string_view message, bool closable)
{
    bool closed = false;
    // The height is calculated here. With an automatic one, Dear ImGui draws the tooltip flat and empty the first time.
    const ImGuiStyle& style = ImGui::GetStyle();
    const float side = style.FramePadding.x, button = ImGui::GetFrameHeight();
    const float wrap = ImGui::GetContentRegionAvail().x - side * 2 - ImGui::CalcTextSize("⚠").x - style.ItemSpacing.x - (closable ? button + px(8) : 0);
    const float lines = ImGui::CalcTextSize(message.data(), message.data() + message.size(), false, std::max(wrap, 1.0f)).y;
    const float height = (closable ? std::max(lines + style.FramePadding.y, button) : lines) + px(6) * 2;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, withAlpha(palette().warning, 0.10f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { side, px(6) });
    const bool shown = ImGui::BeginChild(id, { 0, height }, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (shown)
    {
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        if (closable) ImGui::AlignTextToFramePadding();
        coloredText(palette().warning, "⚠");
        ImGui::SameLine();
        ImGui::PushTextWrapPos(right - (closable ? button + px(8) : 0));
        text(message);
        ImGui::PopTextWrapPos();
        if (closable)
        {
            ImGui::SameLine(right - button);
            closed = iconButton("##dismiss", Icon::Close, "Dismiss");
        }
    }
    ImGui::EndChild();
    return closed;
}

void smallText(ImU32 color, std::string_view value)
{
    ImGui::PushFont(nullptr, kSmallSize);
    coloredText(color, value);
    ImGui::PopFont();
}

void wrapped(ImU32 color, std::string_view value, float size)
{
    if (size > 0) ImGui::PushFont(nullptr, size);
    ImGui::PushTextWrapPos(0);
    coloredText(color, value);
    ImGui::PopTextWrapPos();
    if (size > 0) ImGui::PopFont();
}

bool primaryButton(const char* label, bool enabled)
{
    const ImU32 accent = palette().accent;
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, withAlpha(accent, 0.88f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, withAlpha(accent, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_Text, palette().surface);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(18), px(8) });
    ImGui::PushFont(fonts().strong, 0);
    const bool pressed = ImGui::Button(label);
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    return pressed;
}

bool link(const char* label, ImU32 color)
{
    if (!color) color = palette().accent;
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::CalcTextSize(label, nullptr, true);
    // In a line with buttons, this aligns it with their texts.
    const float down = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;
    const bool pressed = actionArea(label, { std::max(size.x, 1.0f), size.y + down });
    const bool over = ImGui::IsItemHovered();
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddText({ at.x, at.y + down }, color, label, ImGui::FindRenderedTextEnd(label));
    if (over) list->AddRectFilled({ at.x, at.y + down + size.y - px(1) }, { at.x + size.x, at.y + down + size.y }, color);
    return pressed;
}

bool flatButton(const char* label, bool enabled, ImVec2 size)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, 0u);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    return pressed;
}

void beginFlatButtons()
{
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() - ImGui::GetStyle().FramePadding.x);
}

bool beginChoice(const char* id, const std::string& chosen, float most)
{
    const float arrow = px(18), width = std::min({ ImGui::GetContentRegionAvail().x, px(most), ImGui::CalcTextSize(chosen.data(), chosen.data() + chosen.size()).x + arrow + 1 });
    // In a line of plain text it is only as tall as the text.
    const bool withButtons = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset > 0 || !ImGui::GetCurrentWindow()->DC.IsSameLine;
    const float inset = withButtons ? ImGui::GetStyle().FramePadding.y : 0, height = ImGui::GetTextLineHeight() + inset * 2;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, { at.x + width, at.y + height });
    drawArrow(list, { at.x + width - px(6), at.y + height / 2 }, true, over ? palette().text : palette().muted);
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0u);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0u);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { 0, inset });
    const bool open = ImGui::BeginCombo(id, "", ImGuiComboFlags_HeightLarge | ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    clippedText(list, { at.x, at.y + inset }, width - arrow + 1, palette().text, chosen);
    return open;
}

void drawArrow(ImDrawList* list, ImVec2 center, bool open, ImU32 color, bool up)
{
    const float a = px(3.5f), b = up ? -a / 2 : a / 2;
    const ImVec2 points[] = { open ? ImVec2(center.x - a, center.y - b) : ImVec2(center.x - b, center.y - a), open ? ImVec2(center.x, center.y + b) : ImVec2(center.x + b, center.y),
        open ? ImVec2(center.x + a, center.y - b) : ImVec2(center.x - b, center.y + a) };
    list->AddPolyline(points, 3, color, px(1.4f));
}

void drawIcon(ImDrawList* list, ImVec2 center, Icon icon, ImU32 color)
{
    const float a = px(4.5f), line = px(1.5f), x = std::floor(center.x) + 0.5f, y = std::floor(center.y) + 0.5f;
    auto stroke = [&](std::initializer_list<ImVec2> points, ImDrawFlags flags = 0) { list->AddPolyline(points.begin(), (int)points.size(), color, line, flags); };
    switch (icon)
    {
    case Icon::Plus: stroke({ { x, y - a }, { x, y + a } }); [[fallthrough]];
    case Icon::Minus: stroke({ { x - a, y }, { x + a, y } }); break;
    case Icon::Previous: stroke({ { x + a / 2, y - a }, { x - a / 2, y }, { x + a / 2, y + a } }); break;
    case Icon::Next: stroke({ { x - a / 2, y - a }, { x + a / 2, y }, { x - a / 2, y + a } }); break;
    case Icon::Close:
        stroke({ { x - a * 0.85f, y - a * 0.85f }, { x + a * 0.85f, y + a * 0.85f } });
        stroke({ { x - a * 0.85f, y + a * 0.85f }, { x + a * 0.85f, y - a * 0.85f } });
        break;
    case Icon::Search:
        list->AddCircle({ x - px(1), y - px(1) }, a, color, 0, line);
        stroke({ { x - px(1) + a * 0.72f, y - px(1) + a * 0.72f }, { x + a * 1.35f, y + a * 1.35f } });
        break;
    case Icon::Help:
        list->PathArcTo({ x, y - a * 0.55f }, a * 0.62f, -IM_PI, IM_PI * 0.35f);
        list->PathLineTo({ x, y + a * 0.35f });
        list->PathStroke(color, line);
        list->AddCircleFilled({ x, y + a * 1.05f }, line * 0.65f, color);
        break;
    case Icon::Warning:
        stroke({ { x, y - a * 1.15f }, { x + a * 1.3f, y + a }, { x - a * 1.3f, y + a } }, ImDrawFlags_Closed);
        stroke({ { x, y - a * 0.35f }, { x, y + a * 0.3f } });
        break;
    }
}

bool iconButton(const char* id, Icon icon, const char* help, bool enabled)
{
    const float side = ImGui::GetFrameHeight();
    const bool pressed = flatButton(id, enabled, { side, side });
    const bool over = enabled && ImGui::IsItemHovered();
    const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    tooltip(help);
    drawIcon(ImGui::GetWindowDrawList(), { (from.x + to.x) / 2, (from.y + to.y) / 2 }, icon, over ? palette().text : withAlpha(palette().muted, enabled ? 1 : 0.45f));
    return pressed;
}

namespace
{
constexpr float kCardPadding = 14, kCardMark = 28;
ImVec2 cardHelpSize(const char* help, float width)
{
    ImGui::PushFont(nullptr, kSmallSize);
    const ImVec2 size = ImGui::CalcTextSize(help, nullptr, false, std::max(width - px(kCardPadding * 2 + kCardMark), px(40)));
    ImGui::PopFont();
    return size;
}
}

float choiceCardHeight(const char* help, float width) { return px(kCardPadding * 2 + 4) + ImGui::GetTextLineHeight() + cardHelpSize(help, width).y; }

bool choiceCard(const char* label, const char* help, bool chosen, float width, float height)
{
    const Palette& p = palette();
    if (height <= 0) height = choiceCardHeight(help, width);
    const ImVec2 at = ImGui::GetCursorScreenPos(), end{ at.x + width, at.y + height };
    const bool pressed = actionArea(label, { width, height });
    const bool over = ImGui::IsItemHovered();
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, end, over ? p.field : p.panel, px(kPanelRounding));
    if (chosen) list->AddRectFilled(at, end, withAlpha(p.accent, 0.10f), px(kPanelRounding));
    list->AddRect(at, end, chosen ? p.accent : over ? p.waiting : p.grid, px(kPanelRounding), px(chosen ? 1.5f : 1.0f));
    const float pad = px(kCardPadding), radius = px(7), line = ImGui::GetTextLineHeight();
    const ImVec2 mark{ at.x + pad + radius, at.y + pad + line / 2 };
    list->AddCircle(mark, radius, chosen ? p.accent : p.muted, 0, px(1.5f));
    if (chosen) list->AddCircleFilled(mark, px(3.5f), p.accent);
    const float x = at.x + pad + px(kCardMark), wrap = std::max(width - px(kCardPadding * 2 + kCardMark), px(40));
    list->AddText(fonts().strong, ImGui::GetFontSize(), { x, at.y + pad }, p.text, label, ImGui::FindRenderedTextEnd(label));
    ImGui::PushFont(nullptr, kSmallSize);
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), { x, at.y + pad + line + px(4) }, p.muted, help, nullptr, wrap);
    ImGui::PopFont();
    return pressed;
}

bool beginField(const char* id, const char* chosen)
{
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::CalcItemWidth(), height = ImGui::GetFrameHeight();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const bool open = ImGui::BeginCombo(id, chosen, ImGuiComboFlags_HeightLarge | ImGuiComboFlags_NoArrowButton);
    drawArrow(list, { at.x + width - px(14), at.y + height / 2 }, true, palette().muted);
    return open;
}

bool menuButton(const char* label)
{
    const float arrow = px(14);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, { 0, 0.5f });
    const bool pressed = flatButton(label, true, { ImGui::CalcTextSize(label, nullptr, true).x + arrow + ImGui::GetStyle().FramePadding.x * 2, 0 });
    ImGui::PopStyleVar();
    const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    drawArrow(ImGui::GetWindowDrawList(), { to.x - ImGui::GetStyle().FramePadding.x - px(4), (from.y + to.y) / 2 }, true, palette().muted);
    return pressed;
}

bool beginDialog(const char* title, bool* open, ImGuiWindowFlags flags)
{
    // Aligns the title with the contents.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { ImGui::GetStyle().WindowPadding.x, px(8) });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(kPanelRounding));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, palette().raised);
    ImGui::PushStyleColor(ImGuiCol_TitleBg, palette().raised);
    const bool shown = ImGui::BeginPopupModal(title, open, flags);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    return shown;
}

bool beginCenteredDialog(const char* title, float width)
{
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    width = std::min(width, viewport->WorkSize.x);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, { 0.5f, 0.5f });
    ImGui::SetNextWindowSizeConstraints({ width, 0 }, { width, viewport->WorkSize.y });
    bool open = true;       // gives the title a cross, which makes BeginPopupModal close the dialog
    return beginDialog(title, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
}

void endDialog()
{
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

bool disclosure(const char* id, std::string_view label, ImU32 color, bool openAtFirst)
{
    ImGuiStorage* state = ImGui::GetStateStorage();
    const ImGuiID key = ImGui::GetID(id);
    bool open = state->GetBool(key, openAtFirst);
    const float arrow = px(18), wrap = std::max(ImGui::GetContentRegionAvail().x - arrow, px(40));
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::CalcTextSize(label.data(), label.data() + label.size(), false, wrap);
    const float height = size.y + px(8);
    if (actionArea(id, { arrow + size.x, height })) state->SetBool(key, open = !open);
    if (ImGui::IsItemHovered()) color = palette().text;
    ImDrawList* list = ImGui::GetWindowDrawList();
    drawArrow(list, { at.x + px(5), at.y + px(4) + ImGui::GetTextLineHeight() / 2 }, open, color);
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), { at.x + arrow, at.y + px(4) }, color, label.data(), label.data() + label.size(), wrap);
    return open;
}

void openDisclosure(const char* id) { ImGui::GetStateStorage()->SetBool(ImGui::GetID(id), true); }

bool beginSection(const char* id, float width) { return ImGui::BeginChild(id, { width, 0 }, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened); }
void endSection() { ImGui::EndChild(); }

bool beginPanel(const char* id, ImVec2 size, ImGuiWindowFlags flags)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, palette().panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(16), px(14) });
    const bool shown = ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened | (size.y == 0 ? ImGuiChildFlags_AutoResizeY : 0), flags);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    return shown;
}
void endPanel() { ImGui::EndChild(); }

void factStrip(const char* id, std::span<const Fact> facts)
{
    if (facts.empty()) return;
    const Palette& p = palette();
    const float padX = px(16), padY = px(10), between = px(1);
    auto measure = [](ImFont* font, float size, const std::string& value) {
        ImGui::PushFont(font, size);
        const ImVec2 out = ImGui::CalcTextSize(value.data(), value.data() + value.size());
        ImGui::PopFont();
        return out;
    };
    float widest = 0, labelHeight = 0, valueHeight = 0;
    for (const Fact& fact : facts)
    {
        const ImVec2 label = measure(nullptr, kSmallSize, fact.label), value = measure(fonts().strong, kSubtitleSize + 2, fact.value);
        const float unit = fact.unit.empty() ? 0 : px(5) + measure(nullptr, kSmallSize, fact.unit).x;
        widest = std::max({ widest, label.x, value.x + unit });
        labelHeight = std::max(labelHeight, label.y);
        valueHeight = std::max(valueHeight, value.y);
    }
    const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f), height = padY * 2 + labelHeight + between + valueHeight;
    const int count = (int)facts.size(), fit = std::clamp((int)(width / (widest + padX * 2)), 1, count);
    const int rows = (count + fit - 1) / fit, columns = (count + rows - 1) / rows;      // spread evenly, so that the last row does not have a single one
    const float cell = width / (float)columns;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, { at.x + width, at.y + height * (float)rows }, p.panel, px(kPanelRounding));
    ImGui::PushID(id);
    for (int i = 0; i < count; ++i)
    {
        const Fact& fact = facts[(size_t)i];
        const int column = i % columns, row = i / columns;
        const ImVec2 from{ std::floor(at.x + cell * (float)column), at.y + height * (float)row };
        if (column) list->AddRectFilled({ from.x, from.y + padY }, { from.x + 1, from.y + height - padY }, p.grid);
        if (row && !column) list->AddRectFilled({ at.x + padX, from.y }, { at.x + width - padX, from.y + 1 }, p.grid);
        const float x = from.x + padX, room = cell - padX * 2 + 1, y = from.y + padY;
        ImGui::PushFont(nullptr, kSmallSize);
        clippedText(list, { x, y }, room, p.muted, fact.label);
        if (const ImVec2 size = ImGui::CalcTextSize(fact.label.c_str()); !fact.help.empty()) hintUnderline(list, { x, y }, { std::min(size.x, room), size.y });
        ImGui::PopFont();
        ImGui::PushFont(fonts().strong, kSubtitleSize + 2);
        const float wide = ImGui::CalcTextSize(fact.value.data(), fact.value.data() + fact.value.size()).x, baseline = ImGui::GetFontBaked()->Ascent;
        clippedText(list, { x, y + labelHeight + between }, std::min(room, wide + 1), fact.color ? fact.color : p.text, fact.value);
        ImGui::PopFont();
        ImGui::PushFont(nullptr, kSmallSize);
        clippedText(list, { x + wide + px(5), y + labelHeight + between + baseline - ImGui::GetFontBaked()->Ascent }, room - wide - px(5), p.muted, fact.unit);
        ImGui::PopFont();
        if (fact.help.empty()) continue;
        ImGui::SetCursorScreenPos(from);
        ImGui::PushID(i);
        ImGui::Dummy({ cell, height });
        ImGui::PopID();
        explained(fact.help);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy({ width, height * (float)rows });
}

void hairline()
{
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(at, { at.x + ImGui::GetContentRegionAvail().x, at.y + 1 }, palette().grid);
    ImGui::Dummy({ 0, 1 });
}

void sectionGap()
{
    ImGui::Dummy({ 0, px(8) });
    hairline();
    ImGui::Dummy({ 0, px(8) });
}

bool checkbox(const char* label, bool& value)
{
    // The box is as tall as the text and centered in the line.
    const float inset = px(1), down = ImGui::GetStyle().FramePadding.y - inset;
    ImGui::BeginGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + down);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, px(1));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { inset, inset });
    ImGui::PushStyleColor(ImGuiCol_Border, palette().waiting);
    const bool changed = ImGui::Checkbox(label, &value);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    const ImGuiID id = ImGui::GetItemID();
    ImGui::EndGroup();
    ImGui::GetCurrentContext()->LastItemData.ID = id;      // a group has no id, and without one its tooltip could not be reached with the keyboard
    return changed;
}

bool beginTable(const char* id, int columns, float minWidth, ImGuiTableFlags extra, ImVec2 size)
{
    const bool narrow = (size.x > 0 ? size.x : ImGui::GetContentRegionAvail().x) < px(minWidth);
    if (narrow) extra |= ImGuiTableFlags_ScrollX;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable
        | ImGuiTableFlags_Reorderable | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_SizingFixedFit;
    // The text of the table lines up with the rest of the view, so the background of a row goes beyond it on both sides if there is room.
    const float out = ImGui::GetStyle().CellPadding.x, x = ImGui::GetCursorScreenPos().x, width = size.x > 0 ? size.x : ImGui::GetContentRegionAvail().x + size.x;
    const ImDrawList* list = ImGui::GetWindowDrawList();
    if (x - out >= list->GetClipRectMin().x && x + width + out <= list->GetClipRectMax().x)
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - out);
        size.x = width + out * 2;
        extra |= ImGuiTableFlags_PadOuterX;
    }
    else extra |= ImGuiTableFlags_NoPadOuterX;
    if (!ImGui::BeginTable(id, columns, kFlags | extra, size, narrow ? px(minWidth) : 0)) return false;
    ImGui::TableSetupScrollFreeze(narrow ? 1 : 0, 1);
    return true;
}

void endTable()
{
    // Only the lines between rows are always drawn. Those between columns appear under the mouse.
    ImGuiTable* table = ImGui::GetCurrentTable();
    if (table->IsInsideRow) ImGui::TableEndRow(table);
    table->BorderColorLight = table->BorderColorStrong = 0;
    ImGui::EndTable();
}

void setupColumn(const char* title, float width, ImGuiTableColumnFlags flags)
{
    ImGui::TableSetupColumn(title, flags | (width > 0 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch), width > 0 ? px(width) : 0);
}

void tableHeaders(const std::vector<ColumnHelp>& help)
{
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImGuiTableSortSpecs* order = ImGui::TableGetSortSpecs();
    const bool descending = order && order->SpecsCount && order->Specs[0].SortDirection == ImGuiSortDirection_Descending;
    const float arrow = px(14);
    for (int i = 0; i < ImGui::TableGetColumnCount(); ++i)
    {
        if (!ImGui::TableSetColumnIndex(i)) continue;
        const char* name = ImGui::TableGetColumnName(i);
        const ImGuiTableColumnFlags flags = ImGui::TableGetColumnFlags(i);
        const bool sorted = flags & ImGuiTableColumnFlags_IsSorted;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const std::string_view title(name, ImGui::FindRenderedTextEnd(name));
        const float room = ImGui::GetContentRegionAvail().x, width = ImGui::CalcTextSize(name, nullptr, true).x;
        ImGui::PushID(i);
        // ImGui handles the clicks, but its text and arrow are hidden: the arrow is not aligned with the text, so both are drawn below.
        ImGui::PushStyleColor(ImGuiCol_Text, 0u);
        // The keyboard focus enters by the rows. The headers can be reached by going up from the first one.
        ImGui::PushItemFlag(ImGuiItemFlags_NoNavDefaultFocus, true);
        ImGui::TableHeader(name);
        ImGui::PopItemFlag();
        ImGui::PopStyleColor();
        ImGui::PopID();
        const auto about = std::ranges::find(help, i, &ColumnHelp::column);
        // A title without room for it goes first in the tooltip. This replaces the one of ImGui, whose text is hidden too.
        if (const bool cut = width + (sorted ? arrow * 2 : 0) > room; (cut || about != help.end()) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, 0))
        {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40);
            if (cut) text(title);
            if (about != help.end()) text(about->text);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        const bool number = flags & kNumeric;
        const ImU32 color = sorted ? palette().text : palette().muted;
        // The title of a numeric column is right-aligned with its figures, so the arrow goes before it.
        const float x = number ? std::max(at.x + room - width, at.x) : at.x;
        clippedText(list, { x, at.y }, std::max(at.x + room - x, 0.0f) + 1, color, title);
        if (about != help.end()) hintUnderline(list, { x, at.y }, { std::min(width, at.x + room - x), ImGui::GetTextLineHeight() });
        const float middle = number ? x - arrow / 2 - px(2) : x + width + arrow / 2 + px(2);
        if (sorted && width + arrow <= room) drawArrow(list, { middle, at.y + ImGui::GetTextLineHeight() / 2 }, true, color, !descending);
    }
}

bool selectableRow(uint32_t id, bool selected)
{
    ImGui::PushID((int)id);
    if (selected)
    {
        ImGui::PushStyleColor(ImGuiCol_Header, withAlpha(palette().accent, 0.28f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, withAlpha(palette().accent, 0.36f));
    }
    bool pressed = ImGui::Selectable("##row", selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
    if (selected) ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::SameLine(0, 0);
    return pressed;
}

void cellText(std::string_view value)
{
    const ImVec2 size = ImGui::CalcTextSize(value.data(), value.data() + value.size());
    const float width = std::max(ImGui::GetContentRegionAvail().x, 0.0f);   // negative in a column that barely shows
    if (size.x <= width) { text(value); return; }
    clippedText(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), width, ImGui::GetColorU32(ImGuiCol_Text), value);
    ImGui::Dummy({ width, size.y });
    tooltip(value);
}

void cellNumber(std::string_view value)
{
    float width = ImGui::CalcTextSize(value.data(), value.data() + value.size()).x;
    float space = ImGui::GetContentRegionAvail().x - width;
    if (space > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + space);
    text(value);
}

void cellBar(double fraction, ImU32 color, std::string_view value, std::string_view widest)
{
    const float figure = std::max(ImGui::CalcTextSize(widest.data(), widest.data() + widest.size()).x, ImGui::CalcTextSize(value.data(), value.data() + value.size()).x);
    const float room = std::floor(ImGui::GetContentRegionAvail().x - figure - px(8));
    if (room >= px(16))
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float height = ImGui::GetTextLineHeight(), top = std::floor(at.y + height * 0.22f), bottom = std::ceil(at.y + height * 0.78f);
        ImDrawList* list = ImGui::GetWindowDrawList();
        // The background shows the full length of the bar. Rows under the threshold do not have it, because in a long table it would stand out more than the bars.
        if (fraction >= kWorthColor) list->AddRectFilled({ at.x, top }, { at.x + room, bottom }, withAlpha(palette().field, 0.55f), px(2));
        if (fraction > 0) list->AddRectFilled({ at.x, top }, { at.x + std::max(room * (float)std::min(fraction, 1.0), px(1)), bottom }, color, px(2));
    }
    ImGui::PushStyleColor(ImGuiCol_Text, fraction >= kWorthColor ? palette().text : palette().muted);
    cellNumber(value);
    ImGui::PopStyleColor();
}

void heatRow(double fraction)
{
    // The square root makes a row of 10% look different from one of 1%.
    if (fraction >= kWorthColor)
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, withAlpha(palette().heat, kHottestRow * (float)std::sqrt(std::min(fraction, 1.0))));
}

void colorSwatch(ImU32 color)
{
    const float side = px(8), line = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled({ at.x + side / 2, at.y + line / 2 + px(0.5f) }, side / 2, color);
    ImGui::Dummy({ side, line });
    ImGui::SameLine(0, px(7));
}

void legendItem(ImU32 color, const char* label)
{
    colorSwatch(color);
    mutedText(label);
}

ImU32 causeColor(CauseGroup group)
{
    const Palette& p = palette();
    switch (group)
    {
    case CauseGroup::Work:     return p.running;
    case CauseGroup::NoCpu:    return p.ready;
    case CauseGroup::Driver:   return p.interrupt;
    case CauseGroup::Disk:     return p.disk;
    case CauseGroup::Graphics: return p.gpu;
    case CauseGroup::Pause:    return p.pause;
    default:                   return p.unexplained;
    }
}
}

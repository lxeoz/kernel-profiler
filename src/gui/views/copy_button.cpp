#include "gui/views/copy_button.h"
#include "gui/views/table_text.h"
#include "gui/widgets.h"

#include <imgui_internal.h>
#include <utility>

namespace kprof::gui
{
void copyText(const ViewContext& context, const std::string& text)
{
    if (!context.services().leaveFilesAlone) ImGui::SetClipboardText(text.c_str());
}

bool CopyButton::draw(ViewContext& context, const char* label, const char* help, bool enabled)
{
    constexpr double kSaid = 1.5;       // seconds
    const bool said = copiedAt_ >= 0 && ImGui::GetTime() - copiedAt_ < kSaid;
    if (said) context.animate();
    else copiedAt_ = -1;
    ImGui::PushID(this);
    // It keeps the same width, so that nothing moves.
    const bool clicked = flatButton((std::string(said ? "Copied" : label) + "###copy").c_str(), enabled, { widthOf(label), 0 });
    ImGui::PopID();
    if (enabled) tooltip(help);
    return clicked;
}

void CopyButton::copy(const ViewContext& context, const std::string& text)
{
    copyText(context, text);
    copiedAt_ = ImGui::GetTime();
}

float CopyButton::widthOf(const char* label) { return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2; }

void TableCopy::button(ViewContext& context)
{
    available_ = std::exchange(drawn_, false);      // without a table in the last frame there is nothing to copy
    wanted_ = button_.draw(context, kLabel, "Copy these rows, in this order, to paste them in a spreadsheet.", available_);
}

void TableCopy::table(ViewContext& context, std::span<const uint32_t> rows, const std::function<std::vector<std::string>(uint32_t)>& cellsOf)
{
    drawn_ = !rows.empty();
    if (drawn_ != available_) context.animate();
    if (!std::exchange(wanted_, false)) return;
    const ImGuiTable* table = ImGui::GetCurrentTable();
    std::vector<int> columns;
    for (int i = 0; i < table->ColumnsCount; ++i)
        if (const int column = table->DisplayOrderToIndex[i]; ImGui::TableGetColumnFlags(column) & ImGuiTableColumnFlags_IsEnabled) columns.push_back(column);
    std::vector<std::string> header;
    for (int column : columns) header.push_back(ImGui::TableGetColumnName(column));
    std::vector<std::vector<std::string>> texts;
    texts.reserve(rows.size());
    for (uint32_t row : rows)
    {
        std::vector<std::string> cells = cellsOf(row);
        std::vector<std::string>& shown = texts.emplace_back();
        for (int column : columns) shown.push_back(std::move(cells[(size_t)column]));
    }
    button_.copy(context, tableText(header, texts));
}
}

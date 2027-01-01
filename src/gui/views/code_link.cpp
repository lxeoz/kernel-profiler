#include "gui/views/code_link.h"

#include "gui/theme.h"

namespace kprof::gui
{
void showCode(ViewContext& context, const std::string& function)
{
    context.select([function](Selection& s) { s.function = function; });
    context.reveal(kCodeView);
}

bool codeRowLinks(ViewContext& context, const std::string& function)
{
    bool wanted = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
    ImGui::PushID((int)ImGui::GetItemID());
    if (ImGui::BeginPopupContextItem("row"))
    {
        wanted |= ImGui::MenuItem("Show code", "Double click");
        if (ImGui::MenuItem("Copy function name")) ImGui::SetClipboardText(function.c_str());
        ImGui::EndPopup();
    }
    ImGui::PopID();
    ImGui::PopStyleVar();
    if (wanted) showCode(context, function);
    return wanted;
}

bool endsDoubleClick()
{
    return ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] == 2;
}

void anyProcess(Selection& selection)
{
    selection.process.reset();
    selection.thread.reset();
    selection.cpu.reset();
}

void showCodeItem(ViewContext& context, const std::string& function, const char* shortcut)
{
    if (ImGui::MenuItem("Show code", shortcut)) showCode(context, function);
}
}

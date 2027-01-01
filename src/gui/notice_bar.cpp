#include "gui/notice_bar.h"
#include "base/text.h"
#include "gui/widgets.h"

#include <algorithm>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr float kPadding = 6, kGap = 8;
constexpr const char* kEnd = "End it";

const char* actionOf(const RecordingNotice& notice)
{
    if (notice.leftBehind) return kEnd;
    if (!notice.session.empty()) return "See the summary";
    return notice.files.empty() ? "" : notice.files.size() == 1 ? "Open" : "Open one of them";
}

float iconWidth() { return ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x; }

// The width left for the text after the icon, the action and the cross.
float textWidth(const RecordingNotice& notice, float width)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const float action = *actionOf(notice) ? ImGui::CalcTextSize(actionOf(notice)).x + style.FramePadding.x * 2 + px(kGap) : 0;
    return std::max(width - style.FramePadding.x * 2 - iconWidth() - action - ImGui::GetFrameHeight() - px(kGap), px(80));
}

float textHeight(const RecordingNotice& notice, float width) { return ImGui::CalcTextSize(notice.text.c_str(), nullptr, false, textWidth(notice, width)).y; }
float rowHeight(const RecordingNotice& notice, float width) { return std::max(textHeight(notice, width) + ImGui::GetStyle().FramePadding.y * 2, ImGui::GetFrameHeight()) + px(kPadding) * 2; }

std::string leftOutText(size_t count)
{
    return count == 1 ? "An earlier notice is no longer shown. What was recorded is among the captures."
        : std::format("{} earlier notices are no longer shown. What was recorded is among the captures.", count);
}
float leftOutHeight() { return ImGui::GetTextLineHeight() + px(kPadding) * 2; }

void chooseFile(const RecordingNotice& notice, NoticeAnswer& answer)
{
    // Latest first, as in the list of captures.
    for (size_t i = notice.files.size(); i-- > 0;)
    {
        ImGui::PushID((int)i);
        if (ImGui::MenuItem(narrow(notice.files[i].stem().wstring()).c_str())) answer.open = notice.files[i];
        ImGui::PopID();
    }
}

void drawFiles(const RecordingNotice& notice, NoticeAnswer& answer)
{
    // The bar sets these to zero, and a popup needs them.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(10), px(8) });
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { px(8), px(6) });
    if (ImGui::BeginPopup("files"))
    {
        chooseFile(notice, answer);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

void drawRow(const RecordingNotice& notice, size_t index, NoticeAnswer& answer)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool warning = notice.tone == RecordingNotice::Tone::Warning;
    const float width = ImGui::GetContentRegionAvail().x, height = rowHeight(notice, width);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID((int)index);
    ImGui::GetWindowDrawList()->AddRectFilled(at, { at.x + width, at.y + height }, warning ? withAlpha(palette().warning, 0.10f) : palette().panel);

    ImGui::SetCursorScreenPos({ at.x + style.FramePadding.x, at.y + px(kPadding) });
    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    coloredText(warning ? palette().warning : palette().good, warning ? "⚠" : "✓");
    ImGui::SameLine();
    ImGui::SetCursorScreenPos({ at.x + style.FramePadding.x + iconWidth(), ImGui::GetCursorScreenPos().y });
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth(notice, width));
    text(notice.text);
    ImGui::PopTextWrapPos();
    if (!notice.detail.empty()) explained(notice.detail);
    ImGui::EndGroup();

    float right = at.x + width - style.FramePadding.x - ImGui::GetFrameHeight();
    if (const char* action = actionOf(notice); *action)
    {
        right -= ImGui::CalcTextSize(action).x + style.FramePadding.x * 2 + px(kGap);
        ImGui::SetCursorScreenPos({ right, at.y + px(kPadding) });
        if (ImGui::Button(action))
        {
            if (notice.leftBehind) answer.endLeftBehind = true;
            else if (!notice.session.empty()) answer.openSession = notice.session;
            else if (notice.files.size() == 1) answer.open = notice.files[0];
            else ImGui::OpenPopup("files");
        }
        drawFiles(notice, answer);
    }
    ImGui::SetCursorScreenPos({ at.x + width - style.FramePadding.x - ImGui::GetFrameHeight(), at.y + px(kPadding) });
    if (iconButton("##dismiss", Icon::Close, "Dismiss")) answer.dismissed = index;
    ImGui::PopID();
    ImGui::SetCursorScreenPos({ at.x, at.y + height });
}
}

float noticesHeight(const Notices& notices, float width)
{
    float height = notices.leftOut() ? leftOutHeight() : 0;
    for (const RecordingNotice& notice : notices.all()) height += rowHeight(notice, width);
    // One pixel between them, so that two of the same color can be told apart.
    return height + px(1) * (float)std::max<size_t>(notices.all().size(), 1) - px(1);
}

NoticeAnswer drawNotices(const Notices& notices)
{
    NoticeAnswer answer;
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0);
    if (notices.leftOut())
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({ at.x + ImGui::GetStyle().FramePadding.x, at.y + px(kPadding) });
        mutedText(leftOutText(notices.leftOut()));
        ImGui::SetCursorScreenPos({ at.x, at.y + leftOutHeight() });
    }
    for (size_t i = 0; i < notices.all().size(); ++i)
    {
        drawRow(notices.all()[i], i, answer);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({ at.x, at.y + px(1) });
    }
    ImGui::Dummy({ 0, 0 });
    ImGui::PopStyleVar();
    return answer;
}
}

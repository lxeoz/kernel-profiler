#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <chrono>
#include <cmath>

namespace kprof::gui
{
float rowReach() { return px(8); }

bool beginPage(const char* id, float width)
{
    // ImGui clips at half the padding of the window, so this is twice the reach.
    const float padding = rowReach() * 2;
    if (width <= 0) width = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() - padding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { padding, 0 });
    const bool shown = ImGui::BeginChild(id, { width + padding + rowReach(), 0 }, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
    ImGui::PopStyleVar();
    return shown;
}

void selectWholeFrame(const ViewContext& context, const FrameWindow& window)
{
    context.select([frame = window.frame, range = TimeRange{ window.t0, window.t1 }, process = context.trace().graphics.frames[window.frame].process](Selection& s) {
        s.frame = frame;
        s.range = range;
        s.process = process;
        s.thread.reset();
        s.cpu.reset();
        s.function.reset();
    });
}

float doubtTagWidth(std::string_view label)
{
    ImGui::PushFont(nullptr, kSmallSize);
    const float width = ImGui::CalcTextSize(label.data(), label.data() + label.size()).x;
    ImGui::PopFont();
    return std::ceil(width + px(12));
}

void drawDoubtTag(ImDrawList* list, ImVec2 at, std::string_view label)
{
    const float line = ImGui::GetTextLineHeight(), width = doubtTagWidth(label);
    list->AddRect({ at.x + 0.5f, at.y + 0.5f }, { at.x + width - 0.5f, at.y + line - 0.5f }, palette().waiting, px(3));
    ImGui::PushFont(nullptr, kSmallSize);
    list->AddText({ at.x + px(6), std::round(at.y + (line - ImGui::GetTextLineHeight()) / 2) }, palette().text, label.data(), label.data() + label.size());
    ImGui::PopFont();
}

std::string namesNoteText(const Document& document, const KernelNamesNote& note)
{
    if (note.loading()) return "The function names of Windows are still loading: the causes of the slow frames may change.";
    std::string text = note.title + ". " + note.effect + " ";
    if (note.source != NameSource::Exports) return text + note.reason + " " + note.remedy;
    if (document.downloadsSymbols()) return text + "They could not be downloaded: check the connection and open the capture again.";
    return text + "Turn on the download in the Symbols menu and open the capture again.";
}

void drawNamesNote(ViewContext& context, const KernelNamesNote& note)
{
    if (!note.needed()) return;
    if (!note.loading())
    {
        warningBanner("names", namesNoteText(context.document(), note), false);
        return;
    }
    // If the symbols are already on this PC they take 2 or 3 seconds, and a line that comes and goes would only move the page.
    constexpr std::chrono::milliseconds kUsual{ 5000 };
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - context.document().readyAt());
    if (waited < kUsual) return context.drawAgainIn(kUsual - waited + std::chrono::milliseconds(1));
    wrapped(palette().muted, namesNoteText(context.document(), note));
}

bool copyLink(ViewContext& context, const char* label, const char* help)
{
    constexpr double kSaidFor = 1.5;        // seconds
    ImGui::PushID(label);
    float* until = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("until"), 0);
    // It is the same item before and after the click, so that it keeps the keyboard focus.
    const bool said = ImGui::GetTime() < *until;
    const bool pressed = link(((said ? "Copied###" : label + std::string("###")) + label).c_str(), said ? palette().muted : palette().accent);
    tooltip(help);
    if (pressed) *until = (float)(ImGui::GetTime() + kSaidFor);
    if (said) context.animate();
    ImGui::PopID();
    return pressed;
}
}

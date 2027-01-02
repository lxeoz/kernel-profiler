#pragma once
#include "analysis/kernel_names.h"
#include "gui/view.h"

#include <imgui.h>
#include <string>
#include <string_view>

// Parts shared by Overview and Stutters, the two views that are read from top to bottom like a page.
namespace kprof::gui
{
// A part of a view that scrolls. The background of a row can go beyond the text on both sides, while the text
// stays aligned with the rest of the view. A width of 0 = all the space left. ImGui::EndChild must always be called.
bool beginPage(const char* id, float width = 0);
float rowReach();                   // how far the background of a row goes beyond the text

// Selects a frame and its time. What was selected inside another frame goes, because it may be evidence about that one.
void selectWholeFrame(const ViewContext& context, const FrameWindow& window);

// A tag such as "Only a hint" beside what is not certain. It is a word in a box, because a color alone would not be clear.
float doubtTagWidth(std::string_view label);
void drawDoubtTag(ImDrawList* list, ImVec2 at, std::string_view label);       // for a line of text whose top is at that point

// What the causes lack without the names of the functions of Windows, and how to get them from this window.
std::string namesNoteText(const Document& document, const KernelNamesNote& note);
// A banner if the names are missing. While they load it is only a muted line, and only if they take longer than usual.
void drawNamesNote(ViewContext& context, const KernelNamesNote& note);

// A link to copy something with copyText, which then confirms it for a moment. Returns whether it was clicked.
bool copyLink(ViewContext& context, const char* label, const char* help);
}

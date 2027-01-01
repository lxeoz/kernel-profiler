#pragma once
#include "gui/view.h"

// How any view leads to the code of a function, which is another view.
namespace kprof::gui
{
constexpr const char* kCodeView = "code";
constexpr const char* kFunctionsView = "functions";

void showCode(ViewContext& context, const std::string& function);       // by its full name, "module!function"
// For the row just drawn: a double click or its context menu goes to the code. Returns whether it did.
bool codeRowLinks(ViewContext& context, const std::string& function);
// The second click of a double click has just been released. It must not undo what the first one did.
bool endsDoubleClick();
// Removes the limit to a process. An interrupt runs on top of any process, so its samples would be missing.
void anyProcess(Selection& selection);
void showCodeItem(ViewContext& context, const std::string& function, const char* shortcut = nullptr);      // for a context menu
}

#pragma once
#include "gui/view.h"

#include <functional>
#include <span>
#include <string>
#include <vector>

// Copying what a view shows to the clipboard, as text.
namespace kprof::gui
{
// Does nothing with leaveFilesAlone, because the clipboard also belongs to the user.
void copyText(const ViewContext& context, const std::string& text);

class CopyButton
{
public:
    bool draw(ViewContext& context, const char* label, const char* help, bool enabled);     // whether it was clicked
    void copy(const ViewContext& context, const std::string& text);         // the button confirms it for a moment
    static float widthOf(const char* label);

private:
    double copiedAt_ = -1;
};

// "Copy table". The button is drawn before the table, but the order of the rows is only known inside the table, so it takes two calls.
class TableCopy
{
public:
    static constexpr const char* kLabel = "Copy table";
    void button(ViewContext& context);
    // Call it between tableHeaders and endTable, with the rows in the order on screen and a function that gives the texts of a row,
    // for all the columns. It leaves out the columns that the user hid, and keeps the order of the ones that were moved.
    void table(ViewContext& context, std::span<const uint32_t> rows, const std::function<std::vector<std::string>(uint32_t)>& cellsOf);

private:
    CopyButton button_;
    bool wanted_ = false, drawn_ = false, available_ = false;
};
}

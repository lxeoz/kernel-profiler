#pragma once
#include <string>
#include <string_view>
#include <vector>

// Tables as text, to paste in a spreadsheet or a message.
namespace kprof::gui
{
// Tabs between the cells and one line per row, with the header first. Names come from the capture and may hold anything,
// so they are cleaned: they cannot add cells or rows, or be read as a formula.
std::string tableText(const std::vector<std::string>& header, const std::vector<std::vector<std::string>>& rows);
std::string oneLine(std::string_view value);        // without tabs, line breaks or other control characters
}

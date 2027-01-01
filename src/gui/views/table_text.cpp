#include "gui/views/table_text.h"

#include <algorithm>

namespace kprof::gui
{
namespace
{
bool isNumber(std::string_view value)
{
    if (value.starts_with('+') || value.starts_with('-')) value.remove_prefix(1);
    if (value.ends_with('%')) value.remove_suffix(1);
    return value.find_first_of("0123456789") != value.npos && value.find_first_not_of("0123456789.,") == value.npos;
}

// Spreadsheets run a text that looks like a formula, and after a quote they read past the end of the cell.
std::string cellOf(std::string_view value)
{
    std::string cell = oneLine(value);
    const size_t first = cell.find_first_not_of(' ');
    if (first != cell.npos && std::string_view("=+-@\"").contains(cell[first]) && !isNumber(std::string_view(cell).substr(first))) cell.insert(cell.begin(), '\'');
    return cell;
}
}

std::string oneLine(std::string_view value)
{
    std::string out(value);
    std::ranges::replace_if(out, [](char c) { return (unsigned char)c < ' ' || c == 0x7F; }, ' ');
    return out;
}

std::string tableText(const std::vector<std::string>& header, const std::vector<std::vector<std::string>>& rows)
{
    std::string out;
    auto add = [&](const std::vector<std::string>& cells) {
        for (size_t i = 0; i < cells.size(); ++i)
        {
            if (i) out += '\t';
            out += cellOf(cells[i]);
        }
        out += '\n';
    };
    add(header);
    for (const auto& row : rows) add(row);
    return out;
}
}

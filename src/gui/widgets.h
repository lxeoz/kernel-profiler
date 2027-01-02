#pragma once
#include "analysis/cause_group.h"
#include "gui/theme.h"
#include "model/trace.h"

#include <compare>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pieces shared by the views, so that they all read the same. Process, thread and function
// names come from the trace and may contain anything: draw them with text() or cellText(),
// never as a format string or an ImGui identifier.
namespace kprof::gui
{
// Figures
std::string formatCount(uint64_t value);            // 1,234,567
std::string formatMs(double ms);                    // 1,234.56 ms
std::string formatMicros(double us);                // 12.3 µs
std::string formatBytes(uint64_t bytes);            // 256 MB, 1.5 GB
std::string formatPercent(double part, double whole);
std::string formatDuration(const Trace& trace, int64_t ticks);      // in s, ms or µs, whichever reads best
std::string formatTime(const Trace& trace, int64_t time);           // seconds from the start
std::string fileName(const std::filesystem::path& file);
std::string shortened(const std::string& text, size_t limit);       // in bytes; with an ellipsis if it was longer

// Text
void text(std::string_view value);
void mutedText(std::string_view value);
void coloredText(ImU32 color, std::string_view value);
void heading(std::string_view value);               // section title
void tooltip(std::string_view value);               // for the previous item
// A tooltip with something that is said nowhere else: the item also becomes a Tab stop, which shows it.
void explained(std::string_view value);
// For everything drawn by hand that acts as a button. ImGui::InvisibleButton cannot be used from the keyboard;
// this one is pressed with Enter and Space and shows the focus. IsItemHovered is also true while it has the
// focus (but not after a click), so that is all a caller needs to check to highlight it.
bool actionArea(const char* id, ImVec2 size);
bool focusedByKeys();                               // the previous item has the focus, and it is visible
bool asksForMenu();                                 // the right button, the Menu key or Shift+F10 on the previous item
// A dotted line under a text of that size, to show that it has a tooltip.
void hintUnderline(ImDrawList* list, ImVec2 at, ImVec2 size);
// A label with a tooltip, and the dotted line under it if `help` is not empty.
void hintedText(std::string_view value, std::string_view help);
// Drawn at a point without taking up any space, and cut with an ellipsis if it does not fit.
void clippedText(ImDrawList* list, ImVec2 at, float width, ImU32 color, std::string_view value);

constexpr float kSmallSize = 13.5f;
void smallText(ImU32 color, std::string_view value);
void wrapped(ImU32 color, std::string_view value, float size = 0);     // at the edge of the content
bool primaryButton(const char* label, bool enabled = true);
bool checkbox(const char* label, bool& value);          // with a border, because an empty one is hard to see without it
// Text that can be clicked, for actions that do not deserve a button.
bool link(const char* label, ImU32 color = 0);        // 0 = the color of the links
// A button whose background only shows under the mouse.
bool flatButton(const char* label, bool enabled = true, ImVec2 size = {});
void beginFlatButtons();           // moves the first one so that its text, and not its frame, lines up with the content
// A list to choose from that looks like text with an arrow. Closed with ImGui::EndCombo.
bool beginChoice(const char* id, const std::string& chosen, float most = 420);
bool beginField(const char* id, const char* chosen);        // a list with the look of a form field; closed with ImGui::EndCombo
bool menuButton(const char* label);
bool beginDialog(const char* title, bool* open, ImGuiWindowFlags flags = 0);      // closed with endDialog or ImGui::EndPopup
// In the middle of the window, as tall as its content. The width is in pixels, and is reduced if it does not fit.
bool beginCenteredDialog(const char* title, float width);
void endDialog();                                   // also closes it with Escape
// Icons are drawn with lines of the same width, because those of the fonts have different weights and heights.
enum class Icon : uint8_t { Minus, Plus, Previous, Next, Close, Search, Help, Warning };
void drawIcon(ImDrawList* list, ImVec2 center, Icon icon, ImU32 color);
// A square button with only an icon, so it must have a tooltip.
bool iconButton(const char* id, Icon icon, const char* help, bool enabled = true);
// One of several options, with a text that explains it. Returns whether it was clicked. A height of 0 = as tall as its text.
bool choiceCard(const char* label, const char* help, bool chosen, float width, float height = 0);
float choiceCardHeight(const char* help, float width);
// A line with an arrow that opens what comes below. Returns whether it is open. The label can hold names from a capture.
bool disclosure(const char* id, std::string_view label, ImU32 color, bool openAtFirst = false);
void openDisclosure(const char* id);                 // for another item of the same section to open it
void drawArrow(ImDrawList* list, ImVec2 center, bool open, ImU32 color, bool up = false);     // to the right, or down if open
// A part of a page, as tall as its content and without a box. endSection must always be called.
bool beginSection(const char* id, float width = 0);
void endSection();
// The same with a background of its own. They cannot be nested. A height of 0 = as tall as its content.
bool beginPanel(const char* id, ImVec2 size = {}, ImGuiWindowFlags flags = 0);
void endPanel();
// The figures that sum something up, in cells of equal width that wrap to more rows if they do not fit.
struct Fact
{
    std::string label, value, unit = {}, help = {};
    ImU32 color = 0;                                // of the value; 0 = the color of the text
};
void factStrip(const char* id, std::span<const Fact> facts);
void sectionGap();                                  // a thin line between two sections
void hairline();

// A message in the middle of the space left in the window: what is going on and what can be done.
void emptyState(std::string_view title, std::string_view detail);
// A line with a warning icon. Returns whether it was closed with its cross.
bool warningBanner(const char* id, std::string_view message, bool closable);

// Tables: beginTable sets the common style, with a fixed header and sortable columns. The
// setupColumn calls and one tableHeaders come next.
constexpr ImGuiTableColumnFlags kNumeric = ImGuiTableColumnFlags_PreferSortDescending;  // figures: right-aligned, largest first
// Below minWidth (px at 96 DPI) the table scrolls horizontally with the first column fixed,
// instead of squashing it.
bool beginTable(const char* id, int columns, float minWidth, ImGuiTableFlags extra = 0, ImVec2 size = {});
void endTable();
void setupColumn(const char* title, float width, ImGuiTableColumnFlags flags = 0);  // width in px at 96 DPI; 0 = whatever is left
// What a column has in it, for those whose title does not say it all. column: in the order of the setupColumn calls.
struct ColumnHelp
{
    int column = 0;
    const char* text = "";
};
void tableHeaders(const std::vector<ColumnHelp>& help = {});
bool selectableRow(uint32_t id, bool selected);     // at the start of the row; whether it was clicked
void cellText(std::string_view value);              // truncates with an ellipsis and a tooltip
void cellNumber(std::string_view value);            // right-aligned
// A bar with its figure beside it, or only the figure if both do not fit. Below 1% the figure is gray.
// widest: the longest figure of the column, so that all its bars have the same scale.
void cellBar(double fraction, ImU32 color, std::string_view value, std::string_view widest = "100.00%");
void heatRow(double fraction);                      // tints the row by how much of the time it has

// The order of the rows according to the header that was clicked. sort() only sorts again when the
// column, the direction or the data (version) has changed.
class RowOrder
{
public:
    template <class Compare> const std::vector<uint32_t>& sort(size_t count, uint64_t version, Compare compare);
private:
    std::vector<uint32_t> rows_;
    uint64_t version_ = UINT64_MAX;
    int column_ = -1;
    bool descending_ = false;
};

void legendItem(ImU32 color, const char* label);    // color sample and text, inline
// Each family of causes has one color, wherever it appears.
ImU32 causeColor(CauseGroup group);
void colorSwatch(ImU32 color);                      // the sample alone, before a text in the same line
}

#include <algorithm>
#include <numeric>

namespace kprof::gui
{
// compare(column, a, b) compares two rows and returns an ordering, like the <=> operator.
template <class Compare> const std::vector<uint32_t>& RowOrder::sort(size_t count, uint64_t version, Compare compare)
{
    int column = column_;
    bool descending = descending_;
    if (const ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount)
    {
        column = specs->Specs[0].ColumnIndex;
        descending = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
    }
    if (version == version_ && column == column_ && descending == descending_ && rows_.size() == count) return rows_;
    version_ = version;
    column_ = column;
    descending_ = descending;
    rows_.resize(count);
    std::iota(rows_.begin(), rows_.end(), 0u);
    std::ranges::stable_sort(rows_, [&](uint32_t a, uint32_t b) {
        std::partial_ordering order = compare(column, a, b);
        return descending ? order > 0 : order < 0;
    });
    return rows_;
}
}

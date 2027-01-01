#pragma once
#include "analysis/call_tree.h"
#include "gui/file_dialog.h"
#include "gui/views/functions_scope.h"

// The drawing of a flame graph, with its zoom, search and keys. The colors and texts are given from
// outside. Each block is a call, and its width is the share of the time it took. The root is at the top,
// so that the first functions of the thread stay in place while zooming and scrolling.
namespace kprof::gui
{
// What is drawn. It owns nothing: the caller keeps the data alive.
struct FlameContent
{
    uint64_t version = 0;                       // changes whenever anything below does
    std::span<const CallTreeNode> nodes;        // as in CallTree
    std::span<const uint64_t> path;             // identity of each node, which survives a change of version
    std::span<const std::string> names, labels; // by function. An empty name marks a heading, which is not a function
    std::span<const CodeKind> kinds;            // same
    bool stale = false;                         // a newer one is being calculated
};

// One block of the drawing.
struct FlameCell
{
    uint32_t node = 0;                          // the first one if it stands for several
    uint32_t folded = 0;                        // how many narrow siblings it stands for; 0 = a single call
    float x0 = 0, x1 = 0;                       // from the left edge
    int64_t weight = 0;
};

enum class FlameMatch : uint8_t { NoSearch, Match, Other };

struct FlameLook
{
    struct Block
    {
        ImU32 color = 0;                        // opaque
        float strength = 0.5f;                  // opacity over the background
        ImU32 text = 0;                         // 0 = the one that reads best on it
        std::string note;                       // on the right, if it fits after the name
    };
    std::function<Block(uint32_t node, FlameMatch match)> block;
    std::function<void(const FlameCell&)> describe;         // called inside a tooltip
    // How interesting a call is, to choose which call to a function to go to; empty = the widest one.
    std::function<double(uint32_t node)> interest;
};

class FlameCanvas
{
public:
    // Call it before anything else in each frame.
    void update(const FlameContent& content, const std::string& search);
    void draw(ViewContext& context, const FlameContent& content, const FlameLook& look);
    void drawBreadcrumb(ViewContext& context, const FlameContent& content, float room);

    uint32_t zoom() const { return zoom_; }     // the node that fills the width; 0 = everything
    void showAll() { zoom_ = 0; zoomPath_.clear(); }
    // Goes to the most interesting call to that function, zooming in if it would be too narrow.
    void goTo(const FlameContent& content, const FlameLook& look, uint32_t function);

    // Results of the search in the visible part: the weight of the calls that go through a match, and the number of functions that match.
    int64_t matched() const { return matched_; }
    size_t matchedFunctions() const { return matchedFunctions_; }
    // Own time of the visible part, by kind of code. Known after drawing.
    const std::array<int64_t, kCodeKinds>& ownByKind() const { return ownByKind_; }

private:
    struct LayoutKey
    {
        uint64_t version = 0;
        uint32_t zoom = 0;
        float width = 0, minWidth = 0;
        bool compact = false;
        bool operator==(const LayoutKey&) const = default;
    };

    void findMatches(const FlameContent& content);
    void zoomTo(const FlameContent& content, uint32_t node);
    void zoomOut(const FlameContent& content);
    void layout(const FlameContent& content, const LayoutKey& key);
    void placeCells(const FlameContent& content, const LayoutKey& key);
    void placeRows(const FlameContent& content, const LayoutKey& key);
    uint32_t rowCount() const { return (uint32_t)rows_.size() - 1; }
    uint32_t rowAt(float y) const;              // the last one if y is below all of them; 0 if there are none
    const FlameCell* cellAt(ImVec2 origin, ImVec2 mouse) const;
    const FlameCell* find(uint32_t node, uint32_t& row) const;
    void setCursor(const FlameContent& content, uint32_t node);
    void scrollToRow(uint32_t row) const;
    void followSelection(ViewContext& context, const FlameContent& content, const FlameLook& look);
    void drawCells(ViewContext& context, const FlameContent& content, const FlameLook& look, ImVec2 origin, const FlameCell* under) const;
    void openMenuWithKeys(const FlameContent& content, ImVec2 origin);
    void handleMouse(ViewContext& context, const FlameContent& content, const FlameCell* under);
    void handleKeys(ViewContext& context, const FlameContent& content, const FlameLook& look, ImVec2 origin);
    void drawMenu(ViewContext& context, const FlameContent& content, uint32_t node);
    struct Ink
    {
        float strength = 0;
        ImU32 text = 0;
    };
    Ink inkOn(ImU32 color, float strength) const;
    void select(ViewContext& context, const FlameContent& content, uint32_t node);

    std::vector<uint64_t> zoomPath_;            // paths from the root to the zoomed node
    uint64_t cursorPath_ = 0;                   // keyboard position
    uint64_t version_ = 0;                      // of the content that the following nodes belong to
    uint32_t zoom_ = 0, cursor_ = 0;            // node indices; 0 = the root, or none
    uint64_t menuPath_ = 0;                     // block of the open menu
    std::optional<ImVec2> menuAt_;              // its position, if it was opened with the keyboard
    bool keyboard_ = false;                     // the last movement was with the keyboard
    bool scrollToCursor_ = false;
    std::optional<std::string> followed_;       // selected function that has already been scrolled into view

    std::string search_;
    uint64_t matchesVersion_ = 0;
    uint32_t matchesZoom_ = 0;
    std::vector<bool> matches_;                 // by function
    int64_t matched_ = 0;
    size_t matchedFunctions_ = 0;

    LayoutKey layoutFor_;
    std::vector<FlameCell> cells_;              // by row, and from left to right in each one
    std::vector<uint32_t> rows_{ 0 };           // cells of row r: [rows_[r], rows_[r + 1])
    std::vector<float> tops_{ 0 };              // where each row starts, and where the last one ends
    std::array<int64_t, kCodeKinds> ownByKind_{};
    // For each block color, the text color to use at each opacity, in steps of 1%. There are only a few colors.
    mutable std::vector<std::pair<ImU32, std::array<Ink, 101>>> inks_;
};

// Asks where to save the text and writes it. `outcome` must live as long as the view.
void exportText(ViewContext& context, FileType type, const wchar_t* name, std::string contents, std::optional<Notice>& outcome);
}

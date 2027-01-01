#pragma once
#include "session/query.h"
#include "session/selection.h"
#include "gui/views/functions_scope.h"

#include <string>
#include <vector>

// The Ctrl+P box: finds views, functions, threads, processes and modules by name and goes to them.
namespace kprof::gui
{
struct QuickItem
{
    enum class Kind : uint8_t { Function, Thread, Process, Module, View } kind{};
    std::string name;                       // in full, for searching and selecting
    std::string label, detail;              // as shown
    uint32_t index = kNoIndex;              // of the thread or process in the trace, or of the view
    uint64_t weight = 0;                    // to sort by; only comparable within a kind
    double share = 0;                       // of the CPU time used in the capture
    CodeKind code = CodeKind::Unknown;      // of a function or module
    std::vector<uint32_t> processes;        // the ones in which a function or module has samples
};
std::vector<QuickItem> viewItems();
// The views, and then what is in the capture.
std::vector<QuickItem> buildQuickItems(const AnalysisContext& context, std::stop_token stop);
// Indices of the items that contain every word, best matches first.
std::vector<uint32_t> searchItems(const std::vector<QuickItem>& items, std::string_view text, size_t limit);

class QuickOpen
{
public:
    void open(std::string text = {});
    // Where to go when an item is chosen: the view to show and what to search for in it.
    struct Destination
    {
        const char* view = nullptr;
        std::string find;
    };
    std::optional<Destination> draw(Document& document, SelectionHistory& selection);
    bool isOpen() const { return open_; }
    bool settled() const { return !open_ || (!items_.running() && matchesFor_.first == items_.generation()); }

private:
    void drawResults(const std::vector<QuickItem>& items, bool named, std::optional<uint32_t>& chosen);
    void drawRows(const std::vector<QuickItem>& items, std::optional<uint32_t>& chosen);
    static Destination go(const QuickItem& item, SelectionHistory& selection);

    Query<int, std::vector<QuickItem>> items_;
    std::string text_;
    uint64_t revision_ = 0;                 // of text_
    std::pair<uint64_t, uint64_t> matchesFor_{ UINT64_MAX, 0 };     // generation and revision
    std::vector<uint32_t> matches_;
    size_t current_ = 0;                    // in matches_
    bool open_ = false, appearing_ = false, moved_ = false;
};
}

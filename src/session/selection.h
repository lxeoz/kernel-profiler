#pragma once
#include "analysis/frame_blame.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// What the user has selected. Views do not talk to each other: they all read it from here and ask for
// changes, which are applied together at the end of the frame.
namespace kprof
{
struct TimeRange
{
    int64_t t0 = 0, t1 = 0;                 // QPC ticks
    bool empty() const { return t1 <= t0; }
    int64_t length() const { return empty() ? 0 : t1 - t0; }
    bool operator==(const TimeRange&) const = default;
};

// Which slow frames are listed when not all of them are.
struct SlowFilter
{
    uint32_t process = 0;                   // of the game, in Trace::processes
    std::string finding;                    // the frames of the finding with this key (Finding::key); can be empty if there is a cause
    std::optional<CauseId> cause;           // only the frames with this cause, one of those grouped in the finding
    bool operator==(const SlowFilter&) const = default;
};

struct Selection
{
    TimeRange range;                        // the whole capture unless narrowed
    std::optional<uint32_t> process;        // index into Trace::processes
    std::optional<uint32_t> thread;         // index into Trace::threads
    std::optional<uint32_t> cpu;
    std::optional<uint32_t> frame;          // index into Graphics::frames
    std::optional<std::string> function;    // by name: a function spans many addresses
    std::optional<SlowFilter> slow;
    bool operator==(const Selection&) const = default;
};

using SelectionChange = std::function<void(Selection&)>;

// The current selection, with a history to go back and forward. Interface thread only.
class SelectionHistory
{
public:
    explicit SelectionHistory(Selection initial = {});
    const Selection& current() const { return entries_[position_]; }

    // Changes accumulate and are not visible until apply(). change() adds a step to the history.
    // preview() is for dragging: each call replaces the previous one, and the change() that ends the
    // gesture leaves a single step.
    void change(SelectionChange change);
    void preview(SelectionChange change);
    bool apply();                           // whether the selection changed

    bool canGoBack() const { return position_ > 0; }
    bool canGoForward() const { return position_ + 1 < entries_.size(); }
    void back();
    void forward();

private:
    std::vector<Selection> entries_;
    size_t position_ = 0;
    std::vector<SelectionChange> pending_;
    bool commit_ = false;                   // one of the pending ones came from change()
    bool previewing_ = false;               // the current entry belongs to an unfinished gesture
};
}

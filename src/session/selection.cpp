#include "session/selection.h"

namespace kprof
{
namespace
{
constexpr size_t kMaxHistory = 200;
}

SelectionHistory::SelectionHistory(Selection initial) : entries_{ std::move(initial) }
{
}

void SelectionHistory::change(SelectionChange change)
{
    pending_.push_back(std::move(change));
    commit_ = true;
}

void SelectionHistory::preview(SelectionChange change)
{
    pending_.push_back(std::move(change));
}

bool SelectionHistory::apply()
{
    if (pending_.empty()) return false;
    Selection next = current();
    for (const auto& change : pending_) change(next);
    pending_.clear();
    bool commit = std::exchange(commit_, false);

    bool changed = next != current();
    if (changed && previewing_) entries_[position_] = std::move(next);
    else if (changed)
    {
        entries_.resize(position_ + 1);
        entries_.push_back(std::move(next));
        if (entries_.size() > kMaxHistory) entries_.erase(entries_.begin());
        position_ = entries_.size() - 1;
    }
    // A change with no effect also ends the gesture, because releasing the mouse moves nothing.
    previewing_ = !commit && (previewing_ || changed);
    return changed;
}

void SelectionHistory::back()
{
    if (canGoBack()) --position_;
    previewing_ = false;
}

void SelectionHistory::forward()
{
    if (canGoForward()) ++position_;
    previewing_ = false;
}
}

#pragma once
#include "gui/views/program_picker.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

// F8 and Shift+F8: the next and the previous slow frame by time, whatever view is in front. They belong to the window and not
// to a view, because a view that is closed or behind another one is not drawn. The frames are judged in the background, the
// first time that a key is pressed.
namespace kprof::gui
{
class SlowFrameKeys
{
public:
    // In every frame, outside any window.
    void update(ViewContext& context);
    // Where it went, or why it went nowhere, for a few seconds. Empty once another frame is selected.
    std::string note(const Selection& selection) const;
    bool settled() const { return !steps_; }            // false while the frames are judged for a key already pressed

private:
    struct Strip
    {
        uint32_t process = 0;
        uint64_t swapChain = 0;
        std::vector<FrameWindow> slow;                  // by time
    };

    void step(ViewContext& context, const std::vector<FrameWindow>& slow, int steps);
    void say(ViewContext& context, std::string text, std::optional<uint32_t> frame);

    ProgramPicker picker_;                              // follows the selection, to know which program is being looked at
    Query<int, std::vector<Strip>> strips_;
    int steps_ = 0;                                     // asked for with the keys and not taken yet; negative = back
    std::string note_;
    std::optional<uint32_t> noteFrame_;                 // the one selected while the note makes sense
    std::chrono::steady_clock::time_point noteUntil_;
};
}

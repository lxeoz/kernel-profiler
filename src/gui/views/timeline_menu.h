#pragma once
#include "gui/view.h"

#include <string>
#include <vector>

// The menu of the right button on the timeline: goes from a moment to the code that was running.
namespace kprof::gui::timeline
{
struct MenuFunction
{
    std::string name;                       // "module!function"
    std::string detail;                     // "12 samples"
};

class CodeMenu
{
public:
    // The functions with the samples of a run, those where a thread was waiting in a gap (next = the run
    // that ends it), and the routine of an interrupt.
    void openForRun(ViewContext& context, uint32_t run);
    void openForGap(ViewContext& context, uint32_t next);
    void openForInterrupt(ViewContext& context, uint32_t interrupt);
    void draw(ViewContext& context);        // on every frame, always from the same window

private:
    std::string title_;
    const char* nothing_ = "";              // what to say when there are no functions
    std::vector<MenuFunction> functions_;
    SelectionChange also_;                  // what else is selected, so that the samples are in view
    bool open_ = false;
};
}
